#include "terminal.hpp"
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

using namespace ringlet;

int main() {
    // Keep every control code and mode change off the real terminal.
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    assert(master >= 0 && !grantpt(master) && !unlockpt(master));
    int slave = open(ptsname(master), O_RDWR | O_NOCTTY);
    assert(slave >= 0);
    winsize ws{34, 110, 0, 0};
    assert(ioctl(slave, TIOCSWINSZ, &ws) == 0);
    assert(dup2(slave, STDIN_FILENO) == STDIN_FILENO);
    assert(dup2(slave, STDOUT_FILENO) == STDOUT_FILENO);
    auto send = [&](std::string_view s) {
        assert(::write(master, s.data(), s.size()) == static_cast<ssize_t>(s.size()));
    };
    auto output = [&] {
        std::string text;
        pollfd p{master, POLLIN, 0};
        while (poll(&p, 1, 20) > 0) {
            char buf[1024];
            auto n = read(master, buf, sizeof buf);
            assert(n > 0);
            text.append(buf, n);
        }
        return text;
    };
    auto flags = [&] {
        termios t{};
        assert(!tcgetattr(slave, &t));
        // Check changed flags only. Darwin may also set PENDIN on restoration.
        return t.c_lflag & (ECHO | ICANON | IEXTEN | ISIG);
    };
    auto original = flags();
    {
        Terminal t(true);
        assert(!(flags() & (ECHO | ICANON)));
        assert(t.size() == std::make_pair(110, 34));
        t.write("hello");
        auto start = output();
        assert(start.find("\033[?1049h\033[?25l") != std::string::npos);
        assert(start.find("\033[?1000h\033[?1003h\033[?1006hhello") != std::string::npos);
        assert(t.read(0).key.empty());
        send("a /é猫🧭\t\r\177\f\033[A\033OB\033[C\033[D\033[5~\033[6~\033[H\033OF");
        for (auto key : {"a", " ", "/", "é", "猫", "🧭", "tab", "enter", "backspace", "redraw", "up",
                         "down", "right", "left", "pageup", "pagedown", "home", "end"})
            assert(t.read().key == key);
        send("\033");
        assert(t.read().key == "esc");
        send("\033[<0;1;");
        assert(t.read(10).key.empty());
        send("8M\033[<0;1;8m\033[<2;45;1M\033[<64;3;3M\033[<65;4;5M");
        auto click = t.read();
        assert(click.key == "click" && click.x == 0 && click.y == 7);
        auto right = t.read();
        assert(right.key == "rightclick" && right.x == 44 && right.y == 0);
        assert(t.read().key == "wheelup");
        assert(t.read().key == "wheeldown");
        send("\033[<35;4;10M");
        auto hover = t.read();
        assert(hover.key == "hover" && hover.x == 3 && hover.y == 9);
        send("\033[<0;0;1M\033[<0;9999999999999999;1M\033[<32;1;1M\033[15~\033OP\033q"
             "\033]0;title\a\033Ppayload\033\\\033[200~q\n\033[A\033[20");
        assert(t.read(10).key.empty());
        send("1~\xc3");
        assert(t.read(10).key.empty());
        send("\xa5");
        assert(t.read().key == "å");
        raise(SIGWINCH);
        assert(t.read().key == "redraw");
        raise(SIGINT);
        assert(t.read().key == "quit");
    }
    assert(flags() == original);
    assert(output().find("\033[?1006l\033[?1000l\033[0m\033[?2004l\033[?25h\033[?1049l") !=
           std::string::npos);
    try {
        Terminal t(false);
        send("\033[<0;1;8Mx");
        assert(t.read().key == "x");
        raise(SIGTERM);
        assert(t.read().key == "quit");
        throw 1;
    } catch (int) {
    }
    assert(flags() == original);
    assert(output().find("?1000") == std::string::npos);

    // Simulate shell job control and check mode both while stopped and resumed.
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        alarm(5);
        Terminal t(false);
        raise(SIGTSTP);
        assert(t.read().key == "redraw");
        assert(!(flags() & (ECHO | ICANON)));
        return 0;
    }
    int status = 0;
    assert(waitpid(child, &status, WUNTRACED) == child && WIFSTOPPED(status));
    output();
    assert(flags() == original);
    assert(kill(child, SIGCONT) == 0);
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(flags() == original);
}
