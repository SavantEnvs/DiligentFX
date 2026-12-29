// Leak detection is off by default for every fuzz target (docs: ASan/UBSan stay active).
extern "C" int __lsan_is_turned_off() { return 1; }
