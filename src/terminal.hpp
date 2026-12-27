#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace ringlet {
struct Event {
    std::string key;
    int x = 0, y = 0;
};

// One foreground terminal. Input events and signal requests are handled by read().
class Terminal {
    struct State;
    std::unique_ptr<State> state;

  public:
    explicit Terminal(bool mouse);
    ~Terminal();
    std::pair<int, int> size() const;
    double cell_aspect() const;
    void write(std::string_view s);
    Event read(int timeout_ms = 200);
};
} // namespace ringlet
