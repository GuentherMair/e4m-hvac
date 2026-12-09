#pragma once

// One binary, several topic files: each exposes a runner called by main().
void run_topic_tests();
void run_command_tests();
void run_payload_tests();
void run_discovery_tests();
void run_incoming_tests();
void run_state_tests();
void run_env_tests();
void run_lifecycle_tests();
void run_fuzz_tests();
void run_outdoor_tests();
