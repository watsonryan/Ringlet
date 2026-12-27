#include "terminal.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <deque>
#include <iterator>
#include <poll.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace ringlet {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGTSTP, SIGCONT, SIGWINCH};
// Signals may arrive on the scanner thread.
static_assert(std::atomic_bool::is_always_lock_free);
std::atomic_bool quit, suspend, redraw;

void request(int sig) {
    if (sig == SIGTSTP)
        suspend = true;
    else if (sig == SIGCONT || sig == SIGWINCH)
        redraw = true;
    else
        quit = true;
}

void emit(std::string_view s) {
    while (!s.empty()) {
        auto n = ::write(STDOUT_FILENO, s.data(), s.size());
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            quit = true;
            break;
        }
        s.remove_prefix(static_cast<size_t>(n));
    }
}

Event mouse_event(std::string_view s) {
    // SGR press: <button;column;rowM. Ignore releases and drags.
    int fields[3]{};
    for (int i = 0; i < 3; ++i) {
        auto end = s.data() + s.size();
        auto [p, error] = std::from_chars(s.data(), end, fields[i]);
        if (error != std::errc{} || p == end || *p != (i == 2 ? 'M' : ';')) return {};
        s.remove_prefix(static_cast<size_t>(p - s.data()) + 1);
    }
    if (!s.empty() || fields[1] < 1 || fields[2] < 1) return {};
    Event event{"", fields[1] - 1, fields[2] - 1};
    switch (fields[0] & ~28) { // remove Shift, Alt, Control
    case 0:
        event.key = "click";
        break;
    case 2:
        event.key = "rightclick";
        break;
    case 35:
        event.key = "hover";
        break;
    case 64:
        event.key = "wheelup";
        break;
    case 65:
        event.key = "wheeldown";
        break;
    }
    return event;
}

Event special(std::string_view s, bool mouse) {
    if (s == "A") return {"up"};
    if (s == "B") return {"down"};
    if (s == "C") return {"right"};
    if (s == "D") return {"left"};
    if (s == "H" || s == "1~" || s == "7~") return {"home"};
    if (s == "F" || s == "4~" || s == "8~") return {"end"};
    if (s == "5~") return {"pageup"};
    if (s == "6~") return {"pagedown"};
    if (mouse && s.starts_with('<')) return mouse_event(s.substr(1));
    return {};
}
} // namespace

struct Terminal::State {
    bool mouse = false;
    termios original{};
    struct sigaction previous[std::size(signals)]{};
    size_t installed = 0;
    std::deque<Event> events;
    Clock::time_point escape_deadline{};
    std::string seq;
    int skip = 0;
    enum Mode { plain, escape, csi, intermediate, control_string, paste } mode = plain;

    void enter() const {
        auto settings = original;
        settings.c_lflag &= ~(ICANON | ECHO | IEXTEN);
        settings.c_lflag |= ISIG;
        settings.c_iflag &= ~IXON;
        settings.c_cc[VMIN] = 1;
        settings.c_cc[VTIME] = 0;
        if (tcflush(STDIN_FILENO, TCIFLUSH) || tcsetattr(STDIN_FILENO, TCSANOW, &settings))
            throw std::runtime_error("Cannot configure terminal");
        emit("\033[?1049h\033[?25l\033[?2004h");
        if (mouse) emit("\033[?1000h\033[?1003h\033[?1006h");
    }

    void leave() const {
        if (mouse) emit("\033[?1003l\033[?1006l\033[?1000l");
        emit("\033[0m\033[?2004l\033[?25h\033[?1049l");
        while (tcsetattr(STDIN_FILENO, TCSANOW, &original) && errno == EINTR) {
        }
    }

    ~State() {
        if (installed == std::size(signals)) leave();
        while (installed) {
            --installed;
            sigaction(signals[installed], &previous[installed], nullptr);
        }
    }

    // Keep incomplete sequences across reads. Never dispatch pasted text or the
    // payload of an unrecognized terminal response as commands.
    Event feed(unsigned char c) {
        if (skip) {
            --skip;
            return {};
        }
        if (mode == paste || mode == control_string) {
            seq += static_cast<char>(c);
            if (seq.size() > 6) seq.erase(0, 1);
            if (mode == paste ? seq == "\033[201~" : (c == 7 || seq.ends_with("\033\\"))) {
                seq.clear();
                mode = plain;
            }
            return {};
        }
        if (c == 27) {
            seq.clear();
            mode = escape;
            escape_deadline = Clock::now() + 35ms;
            return {};
        }
        if (mode == escape) {
            if (c == '[' || c == 'O')
                mode = csi;
            else if (c == ']' || c == 'P' || c == 'X' || c == '^' || c == '_')
                mode = control_string;
            else
                mode = (c >= 32 && c <= 47) ? intermediate : plain;
            return {};
        }
        if (mode == intermediate) {
            if (c < 32 || c > 47) mode = plain;
            return {};
        }
        if (mode == csi) {
            if (seq.size() < 64) seq += static_cast<char>(c);
            if (c < 64 || c > 126) return {};
            mode = plain;
            auto code = std::exchange(seq, {});
            if (code == "200~") mode = paste;
            if (code == "M") skip = 3; // legacy mouse reports
            if (code == "[") skip = 1; // Linux console function keys
            return special(code, mouse);
        }

        if (!seq.empty() && (c & 0xc0) != 0x80) seq.clear();
        if (c >= 128) {
            if (seq.empty() && (c < 0xc2 || c > 0xf4)) return {};
            seq += static_cast<char>(c);
            unsigned char lead = seq.front();
            if (seq.size() < (lead < 0xe0 ? 2u : lead < 0xf0 ? 3u : 4u)) return {};
            auto key = std::exchange(seq, {});
            unsigned char second = key[1];
            if ((lead == 0xc2 && second < 0xa0) || (lead == 0xe0 && second < 0xa0) ||
                (lead == 0xed && second >= 0xa0) || (lead == 0xf0 && second < 0x90) ||
                (lead == 0xf4 && second >= 0x90))
                return {};
            return {std::move(key)};
        }
        switch (c) {
        case 3:
            return {"quit"};
        case 8:
        case 127:
            return {"backspace"};
        case 9:
            return {"tab"};
        case 10:
        case 13:
            return {"enter"};
        case 12:
            return {"redraw"};
        default:
            return c >= 32 ? Event{std::string(1, static_cast<char>(c))} : Event{};
        }
    }
};

Terminal::Terminal(bool mouse) : state(std::make_unique<State>()) {
    if (!isatty(STDOUT_FILENO) || tcgetattr(STDIN_FILENO, &state->original))
        throw std::runtime_error("Interactive mode requires a terminal");
    quit = false;
    suspend = false;
    redraw = false;
    struct sigaction action{};
    action.sa_handler = request;
    sigemptyset(&action.sa_mask);
    for (auto sig : signals) {
        if (sigaction(sig, &action, &state->previous[state->installed]))
            throw std::runtime_error("Cannot install terminal signal handlers");
        ++state->installed;
    }
    state->mouse = mouse;
    state->enter();
}

Terminal::~Terminal() = default;

std::pair<int, int> Terminal::size() const {
    winsize w{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) || !w.ws_col || !w.ws_row) return {80, 24};
    return {w.ws_col, w.ws_row};
}

void Terminal::write(std::string_view s) { emit(s); }

double Terminal::cell_aspect() const {
    winsize w{};
    if (!ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) && w.ws_col && w.ws_row && w.ws_ypixel) {
        const double aspect = (double(w.ws_xpixel) / w.ws_col) / (double(w.ws_ypixel) / w.ws_row);
        if (aspect >= 0.25 && aspect <= 1) return aspect;
    }
    return 0.5;
}

Event Terminal::read(int timeout_ms) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        if (quit) return {"quit"};
        if (suspend.exchange(false)) {
            // Do all terminal I/O here, outside the signal handler.
            state->leave();
            raise(SIGSTOP);
            state->enter();
            state->events.clear();
            state->seq.clear();
            state->mode = State::plain;
            state->skip = 0;
            redraw = true;
        }
        if (redraw.exchange(false)) return {"redraw"};
        if (!state->events.empty()) {
            auto e = std::move(state->events.front());
            state->events.pop_front();
            return e;
        }
        auto until = deadline;
        if (state->mode == State::escape) until = std::min(until, state->escape_deadline);
        auto delay = std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()).count();
        pollfd input{STDIN_FILENO, POLLIN, 0};
        int result = poll(&input, 1, static_cast<int>(std::max<int64_t>(0, delay)));
        if (!result) {
            if (state->mode == State::escape && Clock::now() >= state->escape_deadline) {
                state->mode = State::plain;
                return {"esc"};
            }
            return {};
        }
        if (result < 0) {
            if (errno == EINTR) continue;
            return {"quit"};
        }
        char buf[4096];
        auto count = ::read(STDIN_FILENO, buf, sizeof buf);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return {"quit"};
        for (ssize_t i = 0; i < count; ++i) {
            auto e = state->feed(static_cast<unsigned char>(buf[i]));
            if (e.key == "hover" && !state->events.empty() && state->events.back().key == "hover")
                state->events.back() = std::move(e);
            else if (!e.key.empty())
                state->events.push_back(std::move(e));
        }
    }
}
} // namespace ringlet
