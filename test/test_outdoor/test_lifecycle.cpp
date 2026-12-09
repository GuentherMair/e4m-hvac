#include <unity.h>

#include "e4m/outdoor/lifecycle.hpp"

using e4m::outdoor::Lifecycle;

namespace {

void test_the_first_request_creates_the_task_and_later_ones_do_not() {
  Lifecycle l;
  TEST_ASSERT_TRUE(l.want_task());
  TEST_ASSERT_FALSE(l.want_task());
  TEST_ASSERT_FALSE(l.want_task());
}

void test_a_failed_creation_lets_the_next_request_try_again() {
  Lifecycle l;
  TEST_ASSERT_TRUE(l.want_task());
  l.create_failed();
  TEST_ASSERT_TRUE(l.want_task());
}

void test_an_idle_task_exits_and_a_later_request_creates_a_new_one() {
  Lifecycle l;
  l.want_task();
  TEST_ASSERT_TRUE(l.retire([] { return false; }));
  TEST_ASSERT_TRUE(l.want_task());
}

// The change arrived after the task's last config load but before it
// cleared its flag: the request found the task alive and created nothing.
void test_a_change_that_raced_in_keeps_the_task() {
  Lifecycle l;
  l.want_task();
  l.want_task();  // the racing request: no new task
  TEST_ASSERT_FALSE(l.retire([] { return true; }));
  // Still the owner: no second task is wanted.
  TEST_ASSERT_FALSE(l.want_task());
}

// The request came after the flag was cleared: it created a new task, and
// the old one must leave without touching the flag.
void test_a_request_after_the_flag_cleared_hands_over_to_the_new_task() {
  Lifecycle l;
  l.want_task();
  bool created = false;
  const bool exit_now = l.retire([&] {
    created = l.want_task();  // the handler, between the two steps
    return true;              // the token it gave is still there
  });
  TEST_ASSERT_TRUE(created);
  TEST_ASSERT_TRUE(exit_now);
  // The new task owns the flag.
  TEST_ASSERT_FALSE(l.want_task());
}

void test_an_exit_without_a_token_leaves_the_flag_clear() {
  Lifecycle l;
  l.want_task();
  TEST_ASSERT_TRUE(l.retire([] { return false; }));
  TEST_ASSERT_TRUE(l.want_task());
  TEST_ASSERT_FALSE(l.want_task());
}

void test_a_kept_task_can_retire_again_later() {
  Lifecycle l;
  l.want_task();
  TEST_ASSERT_FALSE(l.retire([] { return true; }));
  TEST_ASSERT_TRUE(l.retire([] { return false; }));
  TEST_ASSERT_TRUE(l.want_task());
}

}  // namespace

void run_lifecycle_tests() {
  RUN_TEST(test_the_first_request_creates_the_task_and_later_ones_do_not);
  RUN_TEST(test_a_failed_creation_lets_the_next_request_try_again);
  RUN_TEST(test_an_idle_task_exits_and_a_later_request_creates_a_new_one);
  RUN_TEST(test_a_change_that_raced_in_keeps_the_task);
  RUN_TEST(test_a_request_after_the_flag_cleared_hands_over_to_the_new_task);
  RUN_TEST(test_an_exit_without_a_token_leaves_the_flag_clear);
  RUN_TEST(test_a_kept_task_can_retire_again_later);
}
