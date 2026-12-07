#pragma once

// One binary, several topic files: each exposes a runner called by main().
void run_naming_tests();
void run_scan_tests();
void run_backoff_tests();
void run_captive_tests();
void run_state_tests();
void run_fuzz_tests();
