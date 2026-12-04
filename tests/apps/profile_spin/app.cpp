// The profiler's test app (tests/test_usb_debug.py, Profile): tests/apps/blocktime with audio() spinning about a third
// of each block. A folder of its own, so it isn't built at the same time as blocktime_heavy by another test file.
#define SPIN 30000
#include "../blocktime/app.cpp"
