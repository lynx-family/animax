// Exercise posting and teardown on a real QuickJS N-API runtime, with the
// foreground queue driven by the test instead of a background event loop.

#include "src/jsbridge/bindings/animax/napi_task_runner.h"

#include <deque>
#include <functional>
#include <memory>
#include <utility>

#include "core/runtime/common/napi/shim/shim_napi_env_quickjs.h"
#include "gtest/gtest.h"
#include "quickjs/include/quickjs.h"
#include "third_party/binding/napi/shim/shim_napi_env.h"
#include "third_party/binding/napi/shim/shim_napi_runtime.h"

namespace lynx {
namespace animax {
namespace {

class NapiTaskRunnerTest : public testing::Test {
 protected:
  void SetUp() override {
    auto configuration = napi_create_runtime_configuration();
    napi_runtime_config_foreground_handler(
        configuration,
        [](napi_foreground_cb callback, void* data, void* context) {
          auto& fixture = *static_cast<NapiTaskRunnerTest*>(context);
          fixture.tasks_.push_back([=] { callback(data); });
        },
        this);
    napi_attach_runtime_with_configuration(env_, configuration);
    napi_delete_runtime_configuration(configuration);
    napi_attach_quickjs(env_, context_);
  }

  void TearDown() override {
    Drain();
    CloseRuntime();
    napi_detach_quickjs(env_);
    napi_free_env(env_);
    LEPUS_FreeContext(context_);
    LEPUS_FreeRuntime(runtime_);
  }

  void Drain() {
    while (!tasks_.empty()) {
      auto task = std::move(tasks_.front());
      tasks_.pop_front();
      task();
    }
  }

  void CloseRuntime() {
    if (!closed_) {
      napi_detach_runtime(env_);
      closed_ = true;
    }
  }

  LEPUSRuntime* runtime_ = LEPUS_NewRuntime();
  LEPUSContext* context_ = LEPUS_NewContext(runtime_);
  napi_env env_ = napi_new_env();

 private:
  std::deque<std::function<void()>> tasks_;
  bool closed_ = false;
};

TEST_F(NapiTaskRunnerTest, PostsOnlyThroughTheBoundRunnerAfterMoves) {
  NapiTaskRunner assigned;
  auto unexpected = [] {
    return [] { ADD_FAILURE() << "Unbound runner executed a task"; };
  };
  EXPECT_FALSE(assigned.PostTask(unexpected()));
  NapiTaskRunner source{Napi::Env(env_)};
  NapiTaskRunner moved{std::move(source)};
  EXPECT_FALSE(source.PostTask(unexpected()));
  assigned = std::move(moved);
  EXPECT_FALSE(moved.PostTask(unexpected()));
  int calls = 0;
  ASSERT_TRUE(assigned.PostTask([&] { ++calls; }));
  EXPECT_EQ(calls, 0);
  Drain();
  EXPECT_EQ(calls, 1);
}

TEST_F(NapiTaskRunnerTest, RejectsPostAndReleasesTaskAfterRuntimeClose) {
  NapiTaskRunner runner{Napi::Env(env_)};
  CloseRuntime();
  auto resource = std::make_shared<int>(42);
  std::weak_ptr<int> weak_resource = resource;
  EXPECT_FALSE(runner.PostTask([resource = std::move(resource)] {
    ADD_FAILURE() << "Closed runtime executed task with resource " << *resource;
  }));
  EXPECT_TRUE(weak_resource.expired());
}

TEST_F(NapiTaskRunnerTest, RejectsPostsAfterClosingAnActiveRunner) {
  NapiTaskRunner runner{Napi::Env(env_)};
  int calls = 0;
  ASSERT_TRUE(runner.PostTask([&] { ++calls; }));
  EXPECT_EQ(calls, 0);
  Drain();
  ASSERT_EQ(calls, 1);

  CloseRuntime();
  Drain();
  auto resource = std::make_shared<int>(42);
  std::weak_ptr<int> weak_resource = resource;
  EXPECT_FALSE(runner.PostTask([&, resource = std::move(resource)] {
    ++calls;
    ADD_FAILURE() << "Closed runner executed task with resource " << *resource;
  }));
  EXPECT_TRUE(weak_resource.expired());
  Drain();
  EXPECT_EQ(calls, 1);
}

}  // namespace
}  // namespace animax
}  // namespace lynx
