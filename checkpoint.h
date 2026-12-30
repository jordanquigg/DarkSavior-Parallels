#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace checkpoint {
// All snapshots are taken at VBlank-IN, after composition and before its IRQ.
extern int slot;
inline constexpr int profile_count=5;
extern int requested_profile;
std::string directory();
bool select_profile(int index);
extern uint64_t save_at;
extern bool loading, just_loaded, from_menu, load_backup;
extern std::string channel;
extern std::string executable;
extern bool skip_movie;
extern int64_t epoch;
bool begin();
bool join_request();
bool await_confirmation();
void prepare(int number, bool backup);
void discard_preparation();
void expire_preparation();
bool restore();
void loaded();
bool save();
bool request(bool backup=false);
enum class Status { Empty, Ready, Invalid, Incompatible, Unreadable };
struct Preview {
    Status status=Status::Empty;
    std::wstring time;
    int w=0,h=0;
    std::vector<uint32_t> pixels;
    bool ready() const { return status==Status::Ready; }
};
Preview inspect(int number, bool backup);
void cancel();
int progress();
void ready();
} // namespace checkpoint
