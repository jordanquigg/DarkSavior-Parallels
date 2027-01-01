#pragma once

namespace achievements {
struct Session {
    explicit Session(bool interactive);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
};
void field();
void restored();
bool load_changes_mode();
const wchar_t* next_notice();
}
