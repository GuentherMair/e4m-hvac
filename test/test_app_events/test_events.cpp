#include <unity.h>

#include "e4m/events.hpp"

void setUp() {}
void tearDown() {}

void test_payloads_fit_event_limit() {
  TEST_ASSERT_LESS_OR_EQUAL_UINT(e4m::kMaxEventPayload,
                                 sizeof(e4m::SensorReading));
  TEST_ASSERT_LESS_OR_EQUAL_UINT(e4m::kMaxEventPayload,
                                 sizeof(e4m::HvacSetCmd));
}

void test_bus_header_compiles_and_maps_bases();
void test_capacity_constants_keep_their_margin();
void test_queue_and_stack_follow_the_sizing_rules();
void test_headroom_table();
void test_headroom_defaults_to_the_real_capacity();
void test_stats_default_to_zero();
void test_inflight_starts_empty();
void test_inflight_enter_counts_events_and_bytes();
void test_inflight_leave_lowers_the_level_but_not_the_peak();
void test_inflight_peak_follows_a_later_higher_level();
void test_inflight_a_failed_post_is_taken_back();
void test_inflight_leave_never_goes_below_zero();
void test_inflight_payload_bytes_are_independent_of_event_count();
void test_stats_new_fields_default_to_zero();
void test_latest_table_lists_exactly_the_four_value_events();
void test_latest_table_leaves_commands_links_and_one_shots_alone();
void test_latest_slot_sizes_are_the_payload_sizes();
void test_latest_write_while_idle_asks_for_a_post();
void test_latest_write_while_pending_is_absorbed_and_counted();
void test_latest_reader_sees_the_last_value_written();
void test_latest_failed_post_resets_the_flag_so_the_next_write_posts();
void test_latest_a_dequeued_notification_with_no_subscriber_does_not_stick();
void test_latest_clear_pending_ignores_normal_ids();
void test_latest_a_dispatch_reopens_the_slot_for_a_new_post();
void test_latest_write_between_two_subscribers_is_posted_again();
void test_latest_wrong_size_is_rejected_and_changes_nothing();
void test_latest_bad_size_does_not_set_the_pending_flag();
void test_latest_other_ids_are_not_touched();
void test_latest_each_id_has_its_own_slot_and_flag();
void test_latest_settings_round_trip_keeps_every_byte();
void test_latest_lock_is_balanced_and_never_nested();
void test_latest_take_before_any_write_hands_out_a_zeroed_slot();

void test_empty_patch() {
  e4m::SettingsPatch p;
  TEST_ASSERT_TRUE(p.empty());
  p.fan = e4m::Fan::Quiet;
  TEST_ASSERT_FALSE(p.empty());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_payloads_fit_event_limit);
  RUN_TEST(test_empty_patch);
  RUN_TEST(test_bus_header_compiles_and_maps_bases);
  RUN_TEST(test_capacity_constants_keep_their_margin);
  RUN_TEST(test_queue_and_stack_follow_the_sizing_rules);
  RUN_TEST(test_headroom_table);
  RUN_TEST(test_headroom_defaults_to_the_real_capacity);
  RUN_TEST(test_stats_default_to_zero);
  RUN_TEST(test_inflight_starts_empty);
  RUN_TEST(test_inflight_enter_counts_events_and_bytes);
  RUN_TEST(test_inflight_leave_lowers_the_level_but_not_the_peak);
  RUN_TEST(test_inflight_peak_follows_a_later_higher_level);
  RUN_TEST(test_inflight_a_failed_post_is_taken_back);
  RUN_TEST(test_inflight_leave_never_goes_below_zero);
  RUN_TEST(test_inflight_payload_bytes_are_independent_of_event_count);
  RUN_TEST(test_stats_new_fields_default_to_zero);
  RUN_TEST(test_latest_table_lists_exactly_the_four_value_events);
  RUN_TEST(test_latest_table_leaves_commands_links_and_one_shots_alone);
  RUN_TEST(test_latest_slot_sizes_are_the_payload_sizes);
  RUN_TEST(test_latest_write_while_idle_asks_for_a_post);
  RUN_TEST(test_latest_write_while_pending_is_absorbed_and_counted);
  RUN_TEST(test_latest_reader_sees_the_last_value_written);
  RUN_TEST(test_latest_failed_post_resets_the_flag_so_the_next_write_posts);
  RUN_TEST(test_latest_a_dequeued_notification_with_no_subscriber_does_not_stick);
  RUN_TEST(test_latest_clear_pending_ignores_normal_ids);
  RUN_TEST(test_latest_a_dispatch_reopens_the_slot_for_a_new_post);
  RUN_TEST(test_latest_write_between_two_subscribers_is_posted_again);
  RUN_TEST(test_latest_wrong_size_is_rejected_and_changes_nothing);
  RUN_TEST(test_latest_bad_size_does_not_set_the_pending_flag);
  RUN_TEST(test_latest_other_ids_are_not_touched);
  RUN_TEST(test_latest_each_id_has_its_own_slot_and_flag);
  RUN_TEST(test_latest_settings_round_trip_keeps_every_byte);
  RUN_TEST(test_latest_lock_is_balanced_and_never_nested);
  RUN_TEST(test_latest_take_before_any_write_hands_out_a_zeroed_slot);
  return UNITY_END();
}
