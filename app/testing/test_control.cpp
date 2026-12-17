#include "test_control.h"
namespace sx_app {
const char* test_case_name(test_case value)
{
    switch (value) {
    case test_case::rotation_cycle: return "rotation_cycle";
    case test_case::monkey: return "monkey";
    case test_case::preview_cycle: return "preview_cycle";
    case test_case::recording_cycle: return "recording_cycle";
    case test_case::combined_cycle: return "combined_cycle";
    }
    return "unknown";
}
const char* test_state_name(test_state value)
{
    switch (value) {
    case test_state::idle: return "idle";
    case test_state::preparing: return "preparing";
    case test_state::running: return "running";
    case test_state::cleaning: return "cleaning";
    case test_state::passed: return "passed";
    case test_state::failed: return "failed";
    case test_state::stopped: return "stopped";
    }
    return "unknown";
}

}
