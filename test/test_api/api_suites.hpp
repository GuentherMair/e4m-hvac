#pragma once

// One binary, several topic files: each exposes a runner called by main().
void run_matrix_tests();
void run_hvac_tests();
void run_config_tests();
void run_state_tests();
void run_hostile_tests();
