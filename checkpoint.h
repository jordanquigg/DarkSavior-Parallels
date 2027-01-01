#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace checkpoint {
// All snapshots are taken at VBlank-IN, after composition and before its IRQ.
extern int slot;
inline constexpr int profile_count=5;
struct ProfileInfo { int states=0; bool bank=false; };
ProfileInfo profile_info(int index);
extern int requested_profile;
std::string directory();
bool select_profile(int index);
extern uint64_t save_at;
enum class Source { Slot, Backup, Undo, Recovery };
extern Source source;
extern bool loading, just_loaded, skip_movie;
extern int64_t epoch;
bool begin();
// The machine catches this at the outer dispatch loop, after the current
// translated calls and interrupt guards have unwound.
struct Reload {};
struct InvalidContinuation {};
bool request(Source target);
bool can_undo();
bool restore();
bool recover();
void loaded();
bool save();
enum class Status { Empty, Ready, Invalid, Incompatible, Unreadable };
struct Preview {
    Status status=Status::Empty;
    std::wstring time;
    int w=0,h=0;
    std::vector<uint32_t> pixels;
    bool ready() const { return status==Status::Ready; }
};
Preview inspect(int number, bool backup);
} // namespace checkpoint
