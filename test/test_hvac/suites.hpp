#pragma once

// Each topic file registers its tests; test_main.cpp owns main().
void run_fake_unit_tests();
void run_validate_tests();
void run_link_tests();
void run_poll_tests();
void run_command_tests();
void run_state_tests();
void run_remote_tests();
void run_soak_tests();
void run_wrap_republish_tests();
