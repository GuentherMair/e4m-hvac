#pragma once

// One binary, several topic files: each exposes a runner called by main().
void run_guard_tests();
void run_http_tests();
void run_lock_tests();
void run_json_util_tests();
void run_router_tests();
void run_matrix_tests();
void run_admission_tests();
void run_login_tests();
void run_hvac_tests();
void run_config_tests();
void run_setup_tests();
void run_system_tests();
void run_ota_tests();
void run_sse_tests();
void run_state_tests();
void run_hostile_tests();
