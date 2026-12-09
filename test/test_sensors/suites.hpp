#pragma once

// One entry point per topic file; test_main.cpp owns main() (one binary).
void run_derived_tests();
void run_demand_tests();
void run_demand_outdoor_tests();
void run_fake_i2c_tests();
void run_sht40_tests();
void run_bmp280_tests();
void run_env4_tests();
void run_bme688_tests();
void run_scheduler_tests();
