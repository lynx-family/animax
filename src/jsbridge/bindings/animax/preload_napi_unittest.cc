// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// Runs the AnimaXPreload JS API in QuickJS against fake page services. These
// cases check what JS observes, so they stay valid when the native layers
// behind the bindings are reorganized.

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/runtime/common/napi/shim/shim_napi_env_quickjs.h"
#include "gtest/gtest.h"
#include "include/player/animax_player.h"
#include "include/player/animax_player_builder.h"
#include "include/player/animax_surface.h"
#include "include/resource/bitmap.h"
#include "include/resource/raw_data.h"
#include "quickjs/include/quickjs.h"
#include "skity/graphic/bitmap.hpp"
#include "skity/render/canvas.hpp"
#include "src/base/thread/task_runner.h"
#include "src/jsbridge/bindings/animax/napi_composition.h"
#include "src/jsbridge/bindings/animax/napi_preloaded_audio.h"
#include "src/jsbridge/bindings/animax/preload_host.h"
#include "src/jsbridge/bindings/animax/preloaded_resource.h"
#include "src/model/composition_model.h"
#include "src/render/canvas.h"
#include "src/resource/asset/audio_asset.h"
#include "src/resource/loader/lambda_loader.h"
#include "src/testing/font_test_data.h"
#include "third_party/binding/napi/shim/shim_napi.h"
#include "third_party/binding/napi/shim/shim_napi_env.h"
#include "third_party/binding/napi/shim/shim_napi_runtime.h"
#include "third_party/napi/include/napi_module.h"

namespace lynx {
namespace animax {
namespace {

using ResourceLoader = Loader<ResourceRequest, ResourceResponse>;

// An image slot, a font and a "title" text layer.
constexpr char kTemplate[] =
    R"({"v":"5.7.4","fr":30,"ip":0,"op":60,"w":100,"h":100,"ddd":0,)"
    R"("assets":[{"id":"image_0","w":1,"h":1,"u":"https://example.com/",)"
    R"("p":"a.png","e":0}],)"
    R"("fonts":{"list":[{"origin":3,"fName":"Font-A","fFamily":"A",)"
    R"("fStyle":"Regular","ascent":75,"fPath":"https://example.com/a.ttf"}]},)"
    R"("layers":[{"ddd":0,"ind":1,"ty":5,"nm":"title","sr":1,)"
    R"("ks":{"o":{"a":0,"k":100},"r":{"a":0,"k":0},"p":{"a":0,"k":[0,0,0]},)"
    R"("a":{"a":0,"k":[0,0,0]},"s":{"a":0,"k":[100,100,100]}},)"
    R"("t":{"d":{"k":[{"s":{"t":"old","f":"Font-A","s":10,"j":0,"tr":0,)"
    R"("lh":12,"ls":0,"fc":[0,0,0]},"t":0}]},"m":{"g":1,"a":{"a":0,)"
    R"("k":[0,0]}},"a":[]},"ip":0,"op":60,"st":0,"bm":0}],"markers":[]})";

// An AlphaPlayer package whose main video is output.mp4.
constexpr char kAlphaConfig[] =
    R"({"portrait":{"videoW":1136,"f":226,"h":1624,"align":2,)"
    R"("aFrame":[0,0,375,812],"rgbFrame":[375,0,750,1624],"w":750,"v":1,)"
    R"("path":"output.mp4","videoH":1632}})";

constexpr char kBadJson[] = "{";
constexpr uint8_t kCorruptFont[] = {1, 2, 3};
constexpr uint32_t kPixel = 0;

// Installed in every test. Callbacks append "<key>:<success>:<code>" to
// events, and loaded objects and preparation reports are kept in saved[key].
constexpr char kHelpers[] = R"(
  globalThis.events = [];
  globalThis.saved = {};
  globalThis.load = (key, kind, url, options) => {
    const done = (ok, value, code) => {
      saved[key] = value;
      events.push(key + ':' + ok + ':' + code);
    };
    if (kind === 'composition') {
      AnimaXPreload.loadComposition(url, options, done);
    } else {
      AnimaXPreload.loadResource(kind, url, options, done);
    }
  };
  globalThis.done = (key) => (ok, code) => {
    events.push(key + ':' + ok + ':' + code);
  };
  globalThis.bind = (key, element, composition, requestId) => {
    element.updateComposition(composition, requestId, (ok, report, code) => {
      saved[key] = report;
      events.push(key + ':' + ok + ':' + code);
    });
  };
  globalThis.summary = (report) =>
      report.successes.map((e) => e.type + '/' + e.id).join() + '|' +
      report.failures.map(
          (e) => e.type + '/' + e.id + '/' + e.stage + '/' + e.code).join();
  globalThis.thrown = (call) => {
    try {
      call();
      return 'none';
    } catch (error) {
      return error.code;
    }
  };
  void 0;
)";

std::string Quote(const std::string& text) { return "'" + text + "'"; }

// The arguments a page passes to getCompositionElement for this player.
std::string ElementArguments(const AnimaXPlayer& player) {
  return Quote(player.GetPlayerID()) + ", " +
         Quote(std::to_string(player.GetInstanceToken()));
}

// A software surface the size of kTemplate, so that a bound player builds the
// composition's layers.
class SoftwareSurface final : public AnimaXSurface {
 public:
  SoftwareSurface()
      : AnimaXSurface(kSize, kSize),
        bitmap_(kSize, kSize),
        skity_canvas_(skity::Canvas::MakeSoftwareCanvas(&bitmap_)),
        canvas_(
            CreateAnimaXCanvas(skity_canvas_.get(), kSize, kSize, nullptr)) {}

  void Flush() override { skity_canvas_->Flush(); }
  animax::Canvas* Canvas() override { return canvas_.get(); }
  AnimaXBackend Type() const override { return AnimaXBackend::kSoftware; }
  bool Valid() const override { return skity_canvas_ != nullptr; }

 private:
  static constexpr int32_t kSize = 100;
  skity::Bitmap bitmap_;
  std::unique_ptr<skity::Canvas> skity_canvas_;
  std::unique_ptr<animax::Canvas> canvas_;
};

// The services that fake page hosts provide. Loads run on the shared Resource
// thread and can finish after a test ends, so they own this object rather than
// refer to the test.
class FakePageServices : public std::enable_shared_from_this<FakePageServices> {
 public:
  std::shared_ptr<PreloadHost> MakeHost() {
    return std::make_shared<PreloadHost>(
        [self = shared_from_this()](PreloadHost::Callback done) {
          ++self->capability_requests;
          if (!self->host_error.empty()) {
            done({}, self->host_error);
            return;
          }
          done({self->MakeLoader(), nullptr, 2.f}, {});
        });
  }

  // While held, loading the template's default font blocks the Resource
  // thread, which keeps later operations from starting.
  void HoldDefaultFont(bool hold) {
    {
      std::lock_guard<std::mutex> lock(gate_mutex_);
      hold_default_font_ = hold;
    }
    gate_.notify_all();
  }

  // Waits until a request for the default font is blocked by HoldDefaultFont.
  bool WaitUntilDefaultFontHeld() {
    std::unique_lock<std::mutex> lock(gate_mutex_);
    return gate_.wait_for(lock, std::chrono::seconds(5),
                          [this] { return held_requests_ > 0; });
  }

  std::string host_error;
  std::atomic<bool> default_font_offline{false};
  std::atomic<int> font_requests{0};
  std::atomic<int> capability_requests{0};

 private:
  // Serves the template, a 1x1 bitmap or test font data, and the failures that
  // the URL names.
  ResourceLoader::Ptr MakeLoader() {
    return MakeLambdaLoader<ResourceRequest,
                            ResourceResponse>([self = shared_from_this()](
                                                  ResourceRequest request,
                                                  auto callback) {
      const auto& uri = request.uri_info.uri;
      auto has = [&uri](const char* part) {
        return uri.find(part) != std::string::npos;
      };
      if (request.uri_info.content_type == UriInfo::ContentType::kFont) {
        ++self->font_requests;
      }
      if (has("a.ttf")) {
        self->WaitForDefaultFont();
      }
      if (has("offline") ||
          (has("a.ttf") && self->default_font_offline.load())) {
        callback({}, {.code = kUserDefined, .message = "offline"});
      } else if (has("no-loader")) {
        callback({}, {.code = kNoSuchLoader, .message = "no loader"});
      } else if (has("bad.json")) {
        callback({.payload = MakeRawDataResourcePayload(RawData::MakeRawData(
                      kBadJson, std::strlen(kBadJson), nullptr, nullptr))},
                 {});
      } else if (has("corrupt.ttf")) {
        callback({.payload = MakeRawDataResourcePayload(RawData::MakeRawData(
                      kCorruptFont, sizeof(kCorruptFont), nullptr, nullptr))},
                 {});
      } else if (has("config.json")) {
        callback(
            {.payload = MakeRawDataResourcePayload(RawData::MakeRawData(
                 kAlphaConfig, std::strlen(kAlphaConfig), nullptr, nullptr))},
            {});
      } else if (request.type == ResourceRequestType::kLoadBitmap) {
        callback({.payload = MakeBitmapResourcePayload(
                      Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr))},
                 {});
      } else if (request.uri_info.content_type == UriInfo::ContentType::kFont) {
        callback({.payload = MakeRawDataResourcePayload(MakeTestFontData())},
                 {});
      } else {
        callback({.payload = MakeRawDataResourcePayload(RawData::MakeRawData(
                      kTemplate, std::strlen(kTemplate), nullptr, nullptr))},
                 {});
      }
    });
  }

  void WaitForDefaultFont() {
    std::unique_lock<std::mutex> lock(gate_mutex_);
    ++held_requests_;
    gate_.notify_all();
    gate_.wait(lock, [this] { return !hold_default_font_; });
    --held_requests_;
  }

  std::mutex gate_mutex_;
  std::condition_variable gate_;
  bool hold_default_font_ = false;
  int held_requests_ = 0;
};

// Desktop builds have no audio backend, so neither a template nor a load
// creates audio assets there. This one stands in for a platform asset.
class FakeAudioAsset final : public AudioAsset {
 public:
  using AudioAsset::AudioAsset;
  void LoadLocal(const std::string&) override { is_valid_ = true; }
};

}  // namespace

// Tasks that the bindings dispatch to the JS thread are queued and run by the
// test thread in order, as a page's JS thread would.
class PreloadNapiTest : public ::testing::Test {
 protected:
  PreloadNapiTest()
      : runtime_(LEPUS_NewRuntime()),
        context_(LEPUS_NewContext(runtime_)),
        raw_env_(napi_new_env()),
        env_(raw_env_) {
    Attach(raw_env_, context_);
  }

  ~PreloadNapiTest() override {
    if (other_env_) Detach(other_env_, other_context_);
    Detach(raw_env_, context_);
    LEPUS_FreeRuntime(runtime_);
  }

  void SetUp() override {
    host_ = services_->MakeHost();
    ASSERT_NO_FATAL_FAILURE(InstallPage(env_, host_));
  }

  void TearDown() override {
    services_->HoldDefaultFont(false);
    for (const auto& player : players_) player->Destroy();
    for (auto env : {env_, Napi::Env(other_env_)}) {
      if (!env) continue;
      Napi::ContextScope context_scope(env);
      Napi::HandleScope handle_scope(env);
      PreloadHost::DetachFromEnv(env);
    }
  }

  std::string Eval(const std::string& script) {
    return EvalIn(env_, script.c_str());
  }

  // Opens a second page in the same JS runtime, so each page can reach the
  // other's objects. It has its own preload host and helpers.
  void OpenOtherPage() {
    other_context_ = LEPUS_NewContext(runtime_);
    other_env_ = napi_new_env();
    Attach(other_env_, other_context_);
    other_host_ = services_->MakeHost();
    ASSERT_NO_FATAL_FAILURE(InstallPage(Napi::Env(other_env_), other_host_));
  }

  std::string EvalInOtherPage(const std::string& script) {
    return EvalIn(Napi::Env(other_env_), script.c_str());
  }

  // Makes the other page's saved objects visible to this page as `foreign`.
  void ShareOtherPageObjects() {
    LEPUSValue value;
    {
      Napi::Env other(other_env_);
      Napi::ContextScope context_scope(other);
      Napi::HandleScope handle_scope(other);
      value = napi_js_value_to_quickjs_value(other_env_,
                                             other.Global().Get("saved"));
    }
    Napi::ContextScope context_scope(env_);
    Napi::HandleScope handle_scope(env_);
    env_.Global().Set(
        "foreign",
        Napi::Value(env_, napi_quickjs_value_to_js_value(raw_env_, value)));
  }

  // Runs queued JS-thread tasks until `done` returns true.
  bool RunUntil(const std::function<bool()>& done) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
      if (!RunNextTask(deadline)) return false;
    }
    return true;
  }

  // Runs queued JS-thread tasks until `condition` evaluates to true.
  bool RunUntil(const char* condition) {
    return RunUntil([this, condition] { return Eval(condition) == "true"; });
  }

  // Runs queued JS-thread tasks until none arrives for a while.
  void RunAll() {
    while (RunNextTask(std::chrono::steady_clock::now() +
                       std::chrono::milliseconds(200))) {
    }
  }

  // Waits for the tasks already posted to the Resource thread, which runs them
  // one at a time in order.
  static void DrainResourceThread() {
    std::promise<void> drained;
    GetAnimaXResourceThread()->PostTask([&drained] { drained.set_value(); });
    drained.get_future().wait();
  }

  // Loads the template and an image, and waits for both.
  void LoadCompositionAndImage() {
    Eval(R"(
      load('composition', 'composition', 'https://example.com/a.json');
      load('image', 'image', 'https://example.com/b.png');
    )");
    ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
    ASSERT_EQ("true", Eval("events.includes('composition:true:')"));
    ASSERT_EQ("true", Eval("events.includes('image:true:')"));
    Eval("events.length = 0");
  }

  // Creates a composition-mode player that belongs to `host`, as a page's
  // component does, or to no page when `host` is null. Its scale matches the
  // compositions that the page loads.
  std::shared_ptr<AnimaXPlayer> MakePlayer(
      const std::shared_ptr<PreloadHost>& host) {
    auto player = AnimaXPlayerBuilder().SetScale(2.f).Build();
    player->SetCompositionMode(true);
    if (host) {
      std::weak_ptr<PreloadHost> weak_host = host;
      player->SetCompositionHost(
          weak_host, [weak_host](std::function<void()> commit) {
            auto owner = weak_host.lock();
            return owner && owner->RunIfValid(std::move(commit));
          });
    }
    players_.push_back(player);
    return player;
  }

  std::shared_ptr<AnimaXPlayer> MakePlayer() { return MakePlayer(host_); }

  // Keeps an object that `wrap` creates for this page in saved[key], as a
  // load would.
  void Save(const char* key,
            const std::function<Napi::Object(Napi::Env)>& wrap) {
    Napi::ContextScope context_scope(env_);
    Napi::HandleScope handle_scope(env_);
    env_.Global().Get("saved").As<Napi::Object>().Set(key, wrap(env_));
  }

  std::shared_ptr<FakePageServices> services_ =
      std::make_shared<FakePageServices>();
  std::shared_ptr<PreloadHost> host_;
  std::shared_ptr<PreloadHost> other_host_;
  std::vector<std::shared_ptr<AnimaXPlayer>> players_;

 private:
  void Attach(napi_env env, LEPUSContext* context) {
    auto configuration = napi_create_runtime_configuration();
    napi_runtime_config_foreground_handler(configuration, &Post, this);
    napi_attach_runtime_with_configuration(env, configuration);
    napi_delete_runtime_configuration(configuration);
    napi_attach_quickjs(env, context);
  }

  static void Detach(napi_env env, LEPUSContext* context) {
    // The runtime finalizes the bindings' thread-safe functions, which still
    // need the JS context.
    napi_detach_runtime(env);
    napi_detach_quickjs(env);
    napi_free_env(env);
    LEPUS_FreeContext(context);
  }

  // Loads the module the way a page does, then installs the helpers.
  void InstallPage(Napi::Env env, const std::shared_ptr<PreloadHost>& host) {
    {
      Napi::ContextScope context_scope(env);
      Napi::HandleScope handle_scope(env);
      const napi_module* module = napi_find_module("animax");
      ASSERT_NE(nullptr, module);
      env.Global().Set("AnimaXPreload",
                       Napi::Value(env, module->nm_register_func(
                                            env, Napi::Object::New(env))));
      ASSERT_TRUE(PreloadHost::AttachToEnv(env, host));
    }
    ASSERT_EQ("undefined", EvalIn(env, kHelpers));
  }

  static std::string EvalIn(Napi::Env env, const char* script) {
    Napi::ContextScope context_scope(env);
    Napi::HandleScope handle_scope(env);
    auto result = env.RunScript(script);
    if (env.IsExceptionPending()) {
      return "exception: " +
             env.GetAndClearPendingException().ToString().Utf8Value();
    }
    return result.ToString().Utf8Value();
  }

  static void Post(napi_foreground_cb callback, void* task, void* context) {
    auto* self = static_cast<PreloadNapiTest*>(context);
    // Notify under the lock: once it is released, the test thread may take the
    // task, finish, and destroy this fixture.
    std::lock_guard<std::mutex> lock(self->mutex_);
    self->tasks_.push_back([callback, task] { callback(task); });
    self->ready_.notify_all();
  }

  bool RunNextTask(std::chrono::steady_clock::time_point deadline) {
    std::function<void()> task;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      if (!ready_.wait_until(lock, deadline,
                             [this] { return !tasks_.empty(); })) {
        return false;
      }
      task = std::move(tasks_.front());
      tasks_.pop_front();
    }
    Napi::ContextScope context_scope(env_);
    Napi::HandleScope handle_scope(env_);
    task();
    return true;
  }

  LEPUSRuntime* runtime_;
  LEPUSContext* context_;
  napi_env raw_env_;
  Napi::Env env_;
  LEPUSContext* other_context_ = nullptr;
  napi_env other_env_ = nullptr;
  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<std::function<void()>> tasks_;
};

TEST_F(PreloadNapiTest, ReplacesAnImageOnce) {
  LoadCompositionAndImage();
  Eval(R"(
    saved.composition.updateImage('image_0', saved.image, done('first'));
    saved.composition.updateImage('image_0', saved.image, done('again'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  EXPECT_EQ("first:true:,again:false:Consumed", Eval("events.join()"));
}

TEST_F(PreloadNapiTest, ReplacesAFontAndEditsText) {
  LoadCompositionAndImage();
  Eval("load('font', 'font', 'https://example.com/b.ttf')");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  ASSERT_EQ("font:true:", Eval("events[0]"));
  Eval(R"(
    events.length = 0;
    const c = saved.composition;
    c.updateFont('Font-A', saved.font, done('font'));
    c.updateFont('Font-A', saved.font, done('font-again'));
    c.updateText('title', 'new', done('text'));
    c.updateText('title', '', done('empty-text'));
    c.updateText('subtitle', 'x', done('missing-layer'));
    c.updateText(' ', 'x', done('blank-name'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 6")) << Eval("events.join()");
  // Results arrive in call order.
  EXPECT_EQ(
      "font:true:,font-again:false:Consumed,"
      "text:true:,empty-text:true:,missing-layer:false:ResourceNotFound,"
      "blank-name:false:InvalidArgument",
      Eval("events.join()"));
}

// The clock that a template declares for its audio has no JS view, and desktop
// builds cannot load audio. This case wraps native assets and checks the model
// that binding would hand to the player.
TEST_F(PreloadNapiTest, ReplacingAudioKeepsTheTemplatesClock) {
  auto model = std::make_shared<CompositionModel>(2.f);
  model->GetAudios()["voice"] = std::make_shared<FakeAudioAsset>(
      AudioAssetModel{.id = "voice",
                      .dir_name = "audio/",
                      .file_name = "voice.mp3",
                      .clock = AudioClock::kVideo,
                      .sync_to = "video_0"});
  model->GetAudios()["bgm"] = std::make_shared<FakeAudioAsset>(
      AudioAssetModel{.id = "bgm",
                      .dir_name = "audio/",
                      .file_name = "bgm.mp3",
                      .clock = AudioClock::kSelf});
  const auto& audios = model->GetAudios();
  Save("composition", [&](Napi::Env env) {
    auto composition = std::make_unique<Composition>(
        std::move(model),
        CompositionLoadInfo{.scale = 2.f, .enable_audio = true});
    composition->SetHost(host_);
    return NapiComposition::Wrap(std::move(composition), env);
  });
  // A loaded audio's model names only its file.
  std::map<std::string, const AudioAsset*> loaded;
  for (const char* key : {"newVoice", "newBgm"}) {
    auto asset = std::make_shared<FakeAudioAsset>(AudioAssetModel{
        .file_name = std::string("https://example.com/") + key + ".mp3"});
    asset->LoadLocal("");
    loaded[key] = asset.get();
    Save(key, [&](Napi::Env env) {
      const auto bytes = asset->GetMemoryUsageBytes();
      auto audio = std::make_unique<PreloadedAudio>(std::move(asset), bytes);
      audio->SetHost(host_);
      return NapiPreloadedAudio::Wrap(std::move(audio), env);
    });
  }

  Eval(R"(
    saved.composition.updateAudio('voice', saved.newVoice, done('voice'));
    saved.composition.updateAudio('bgm', saved.newBgm, done('bgm'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  ASSERT_EQ("voice:true:,bgm:true:", Eval("events.join()"));

  // Each slot now holds the loaded file, under the slot's ID and with the
  // clock that the template declared.
  const auto& voice = audios.at("voice");
  EXPECT_EQ(loaded["newVoice"], voice.get());
  EXPECT_EQ("voice", voice->Model().id);
  EXPECT_EQ("https://example.com/newVoice.mp3", voice->Model().file_name);
  EXPECT_EQ(AudioClock::kVideo, voice->Model().clock);
  EXPECT_EQ("video_0", voice->Model().sync_to);
  const auto& bgm = audios.at("bgm");
  EXPECT_EQ(loaded["newBgm"], bgm.get());
  EXPECT_EQ("bgm", bgm->Model().id);
  EXPECT_EQ("https://example.com/newBgm.mp3", bgm->Model().file_name);
  EXPECT_EQ(AudioClock::kSelf, bgm->Model().clock);
  EXPECT_EQ("", bgm->Model().sync_to);
}

TEST_F(PreloadNapiTest, PreloadAssetsReportsEachAssetAndRetriesOnRequest) {
  services_->default_font_offline = true;
  LoadCompositionAndImage();
  constexpr char kPreload[] = R"(
    saved.composition.preloadAssets(%s, (ok, report, code) => {
      saved.report = report;
      events.push('preload:' + ok + ':' + code);
    });
  )";
  auto preload = [&](bool retry_failed) {
    char script[512];
    std::snprintf(script, sizeof(script), kPreload,
                  retry_failed ? "true" : "false");
    Eval("events.length = 0");
    Eval(script);
    return RunUntil("events.length === 1");
  };
  auto report = [this] { return Eval("summary(saved.report)"); };

  ASSERT_TRUE(preload(false)) << Eval("events.join()");
  EXPECT_EQ("preload:true:", Eval("events[0]"));
  EXPECT_EQ("image/image_0|font/Font-A/load/LoadFailed", report());
  const int requests = services_->font_requests;

  // A failed asset is skipped unless the caller asks to retry it.
  services_->default_font_offline = false;
  ASSERT_TRUE(preload(false)) << Eval("events.join()");
  EXPECT_EQ("image/image_0|font/Font-A/load/LoadFailed", report());
  EXPECT_EQ(requests, services_->font_requests);

  ASSERT_TRUE(preload(true)) << Eval("events.join()");
  EXPECT_EQ("image/image_0,font/Font-A|", report());
  EXPECT_EQ(requests + 1, services_->font_requests);
}

TEST_F(PreloadNapiTest, LoadFailuresUseTheCodesJSSees) {
  Eval(R"(
    load('offline', 'composition', 'https://example.com/offline.json');
    load('parse', 'composition', 'https://example.com/bad.json');
    load('no-loader', 'composition', 'https://example.com/no-loader.json');
    load('image-offline', 'image', 'https://example.com/offline.png');
    load('image-no-loader', 'image', 'https://example.com/no-loader.png');
    load('corrupt-font', 'font', 'https://example.com/corrupt.ttf');
  )");
  ASSERT_TRUE(RunUntil("events.length === 6")) << Eval("events.join()");
  EXPECT_EQ(
      "corrupt-font:false:PreparationFailed,image-no-loader:false:"
      "UnsupportedCapability,image-offline:false:LoadFailed,no-loader:false:"
      "UnsupportedCapability,offline:false:LoadFailed,parse:false:ParseFailed",
      Eval("events.sort().join()"));
  EXPECT_EQ("null", Eval("String(saved.offline)"));

  services_->host_error = "No page services";
  Eval(R"(
    events.length = 0;
    AnimaXPreload.loadComposition(
        'https://example.com/a.json', undefined,
        (ok, value, code, message) => events.push(code + ':' + message));
  )");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  EXPECT_EQ("EnvironmentUnavailable:No page services", Eval("events[0]"));
}

TEST_F(PreloadNapiTest, InvalidArgumentsThrowSynchronously) {
  const char* calls[] = {
      "AnimaXPreload.loadComposition(' ', undefined, () => {})",
      "AnimaXPreload.loadComposition('foo://a.json', undefined, () => {})",
      "AnimaXPreload.loadComposition('https://example.com/a.json')",
      "AnimaXPreload.loadComposition('https://example.com/a.json', 1, "
      "() => {})",
      "AnimaXPreload.loadComposition('https://example.com/a.json', "
      "{enableAudio: 1}, () => {})",
      "AnimaXPreload.loadComposition('https://example.com/a.json', "
      "{srcPolyfill: {image_0: 1}}, () => {})",
      "AnimaXPreload.loadResource('gif', 'https://example.com/a.gif', "
      "undefined, () => {})",
      "AnimaXPreload.loadResource('image', 'https://example.com/a.png', "
      "{width: 1}, () => {})",
      "AnimaXPreload.loadResource('image', 'https://example.com/a.png', "
      "{width: 0, height: 1}, () => {})",
      "AnimaXPreload.loadResource('font', 'https://example.com/a.ttf', "
      "{width: 1, height: 1}, () => {})",
  };
  for (const char* call : calls) {
    EXPECT_EQ("InvalidArgument",
              Eval(std::string("thrown(() => ") + call + ")"))
        << call;
  }
  // No call asked the page for its services, so nothing was started.
  EXPECT_EQ(0, services_->capability_requests);
}

TEST_F(PreloadNapiTest, DisposeFailsOnlyUpdatesThatHaveNotCommitted) {
  LoadCompositionAndImage();
  Eval("load('second', 'image', 'https://example.com/c.png')");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  Eval(R"(
    events.length = 0;
    saved.composition.updateImage('image_0', saved.image, done('committed'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");

  // The preparation at the head is loading the default font and the updates
  // behind it wait, so none of them has committed when the composition is
  // disposed.
  services_->HoldDefaultFont(true);
  Eval(R"(
    saved.composition.preloadAssets(false, (ok, report, code) => {
      events.push('preload:' + ok + ':' + code);
    });
  )");
  ASSERT_TRUE(services_->WaitUntilDefaultFontHeld());
  Eval(R"(
    const c = saved.composition;
    c.updateImage('image_0', saved.second, done('queued-image'));
    c.updateText('title', 'x', done('queued-text'));
    c.dispose();
    c.updateImage('image_0', saved.second, done('after-dispose'));
  )");
  // Uncommitted operations fail at dispose, without waiting for the font.
  ASSERT_TRUE(RunUntil("events.length === 4")) << Eval("events.join()");
  services_->HoldDefaultFont(false);
  ASSERT_TRUE(RunUntil("events.length === 5")) << Eval("events.join()");
  EXPECT_EQ(
      "committed:true:,preload:false:Destroyed,queued-image:false:Destroyed,"
      "queued-text:false:Destroyed,after-dispose:false:Destroyed",
      Eval("events.join()"));

  // A failed update leaves the image available for another composition.
  Eval(R"(
    events.length = 0;
    load('other', 'composition', 'https://example.com/a.json');
  )");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  Eval("saved.other.updateImage('image_0', saved.second, done('reused'))");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  EXPECT_EQ("reused:true:", Eval("events[1]"));
}

TEST_F(PreloadNapiTest, DisposeKeepsAnUpdateCommittedBeforeIt) {
  LoadCompositionAndImage();
  Eval(
      "saved.composition.updateImage('image_0', saved.image, "
      "done('committed'))");
  // The update commits on the Resource thread, and its result waits for JS.
  DrainResourceThread();
  Eval(R"(
    saved.composition.updateText('title', 'x', done('queued'));
    saved.composition.dispose();
  )");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  EXPECT_EQ("committed:true:,queued:false:Destroyed", Eval("events.join()"));
}

TEST_F(PreloadNapiTest, DisposedResourcesCannotBeUsed) {
  LoadCompositionAndImage();
  Eval(R"(
    saved.image.dispose();
    saved.image.dispose();
    saved.composition.updateImage('image_0', saved.image, done('disposed'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  EXPECT_EQ("disposed:false:Destroyed", Eval("events[0]"));
}

TEST_F(PreloadNapiTest, AnExitedPageIsNeverCalledBack) {
  LoadCompositionAndImage();
  Eval(R"(
    load('pending', 'image', 'https://example.com/c.png');
    saved.composition.updateImage('image_0', saved.image, done('update'));
  )");
  // The page exits before either result reaches JS.
  host_->Invalidate();
  DrainResourceThread();
  RunAll();
  EXPECT_EQ("0", Eval("events.length"));
  EXPECT_EQ("undefined", Eval("typeof saved.pending"));

  // New calls fail at once.
  Eval(R"(
    AnimaXPreload.loadComposition(
        'https://example.com/a.json', undefined,
        (ok, value, code) => events.push('late:' + ok + ':' + code));
  )");
  EXPECT_EQ("late:false:EnvironmentUnavailable", Eval("events.join()"));
}

TEST_F(PreloadNapiTest, GetCompositionElementChecksTheComponent) {
  auto player = MakePlayer();
  auto unbound = MakePlayer(nullptr);
  auto other_page = std::make_shared<PreloadHost>([](PreloadHost::Callback) {});
  auto foreign = MakePlayer(other_page);
  auto get = [this](const std::string& arguments) {
    return Eval("thrown(() => AnimaXPreload.getCompositionElement(" +
                arguments + "))");
  };
  const auto id = Quote(player->GetPlayerID());
  EXPECT_EQ("InvalidArgument", get(id));
  EXPECT_EQ("InvalidArgument",
            get(id + ", " + std::to_string(player->GetInstanceToken())));
  for (const char* token :
       {"''", "'0'", "'1x'", "'-1'", "'18446744073709551616'"}) {
    EXPECT_EQ("InvalidArgument", get(id + ", " + token)) << token;
  }
  const auto token = Quote(std::to_string(player->GetInstanceToken()));
  EXPECT_EQ("InstanceMismatch", get("'missing', " + token));
  EXPECT_EQ(
      "InstanceMismatch",
      get(id + ", " + Quote(std::to_string(unbound->GetInstanceToken()))));
  EXPECT_EQ("UnsupportedCapability", get(ElementArguments(*unbound)));
  EXPECT_EQ("HostMismatch", get(ElementArguments(*foreign)));
  EXPECT_EQ("none", get(ElementArguments(*player)));

  host_->Invalidate();
  EXPECT_EQ("EnvironmentUnavailable", get(ElementArguments(*player)));
}

TEST_F(PreloadNapiTest, BindsACompositionOnce) {
  LoadCompositionAndImage();
  auto player = MakePlayer();
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  Eval("bind('first', saved.element, saved.composition, 1)");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  EXPECT_EQ("first:true:", Eval("events[0]"));
  // The default assets are ready before the player receives the composition.
  EXPECT_EQ("image/image_0,font/Font-A|", Eval("summary(saved.first)"));
  EXPECT_TRUE(player->IsCurrentInstallation(1));

  // The player owns the composition now.
  Eval(R"(
    bind('again', saved.element, saved.composition, 2);
    saved.composition.updateText('title', 'x', done('edit'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 3")) << Eval("events.join()");
  EXPECT_EQ("first:true:,again:false:Consumed,edit:false:Consumed",
            Eval("events.join()"));
  EXPECT_TRUE(player->IsCurrentInstallation(1));
}

TEST_F(PreloadNapiTest, BothBindingMethodsCheckRequestIdsTheSameWay) {
  LoadCompositionAndImage();
  auto player = MakePlayer();
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  const char* invalid[] = {"0",   "-1",   "1.5",  "NaN",    "Infinity",
                           "'1'", "true", "null", "2 ** 53"};
  for (const char* id : invalid) {
    EXPECT_EQ("InvalidArgument",
              Eval(std::string("thrown(() => "
                               "saved.element.cancelCompositionBinding(") +
                   id + "))"))
        << id;
    Eval(std::string("bind('invalid', saved.element, saved.composition, ") +
         id + ")");
  }
  ASSERT_TRUE(RunUntil("events.length === 9")) << Eval("events.join()");
  EXPECT_EQ("true",
            Eval("events.every((e) => e === 'invalid:false:InvalidArgument')"))
      << Eval("events.join()");
  EXPECT_EQ("none", Eval("thrown(() => saved.element.cancelCompositionBinding("
                         "Number.MAX_SAFE_INTEGER))"));

  // No invalid request was registered, so the smallest valid ID still binds.
  Eval(R"(
    events.length = 0;
    bind('valid', saved.element, saved.composition, 1);
  )");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  EXPECT_EQ("valid:true:", Eval("events[0]"));
}

TEST_F(PreloadNapiTest, CancelStopsOnlyTheMatchingBinding) {
  LoadCompositionAndImage();
  auto player = MakePlayer();
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  // The binding waits for the default font.
  services_->HoldDefaultFont(true);
  Eval(R"(
    bind('cancelled', saved.element, saved.composition, 5);
    saved.element.cancelCompositionBinding(4);
  )");
  ASSERT_TRUE(services_->WaitUntilDefaultFontHeld());
  RunAll();
  EXPECT_EQ("0", Eval("events.length"));
  // The result does not wait for the font.
  Eval("saved.element.cancelCompositionBinding(5)");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  EXPECT_EQ("cancelled:false:Superseded", Eval("events[0]"));
  services_->HoldDefaultFont(false);

  // The composition is kept, and a request older than the cancelled one is
  // rejected.
  Eval("bind('older', saved.element, saved.composition, 3)");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  Eval("bind('newer', saved.element, saved.composition, 6)");
  ASSERT_TRUE(RunUntil("events.length === 3")) << Eval("events.join()");
  EXPECT_EQ("cancelled:false:Superseded,older:false:Superseded,newer:true:",
            Eval("events.join()"));
  EXPECT_TRUE(player->IsCurrentInstallation(6));
}

TEST_F(PreloadNapiTest, ANewerBindingSupersedesAPendingOne) {
  LoadCompositionAndImage();
  Eval("load('second', 'composition', 'https://example.com/a.json')");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  auto player = MakePlayer();
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  services_->HoldDefaultFont(true);
  Eval(R"(
    events.length = 0;
    bind('older', saved.element, saved.composition, 1);
  )");
  ASSERT_TRUE(services_->WaitUntilDefaultFontHeld());
  Eval(R"(
    bind('newer', saved.element, saved.second, 2);
    // The older caller cannot cancel the newer binding.
    saved.element.cancelCompositionBinding(1);
  )");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  services_->HoldDefaultFont(false);
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  EXPECT_EQ("older:false:Superseded,newer:true:", Eval("events.join()"));
  EXPECT_TRUE(player->IsCurrentInstallation(2));

  // The superseded composition was not consumed.
  Eval("saved.composition.updateText('title', 'x', done('edit'))");
  ASSERT_TRUE(RunUntil("events.length === 3")) << Eval("events.join()");
  EXPECT_EQ("edit:true:", Eval("events[2]"));
}

TEST_F(PreloadNapiTest, AnotherPagesObjectsAreRejectedWithoutBlocking) {
  LoadCompositionAndImage();
  auto player = MakePlayer();
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  ASSERT_NO_FATAL_FAILURE(OpenOtherPage());
  auto other_player = MakePlayer(other_host_);
  EvalInOtherPage(R"(
    load('composition', 'composition', 'https://example.com/a.json');
    load('image', 'image', 'https://example.com/b.png');
  )");
  ASSERT_TRUE(
      RunUntil([this] { return EvalInOtherPage("events.length") == "2"; }));
  ASSERT_EQ("composition:true:,image:true:",
            EvalInOtherPage("events.sort().join()"));
  EvalInOtherPage("saved.element = AnimaXPreload.getCompositionElement(" +
                  ElementArguments(*other_player) + ")");
  ShareOtherPageObjects();

  // An image of the other page, and methods of the other page called on this
  // page's objects. None of them may enter this page's queue or register with
  // its player. A borrowed method calls back through the other page, where a
  // callback's global names resolve, so results go to a local array.
  Eval(R"((() => {
    const results = [];
    saved.results = results;
    const c = saved.composition;
    c.updateImage('image_0', foreign.image,
        (ok, code) => results.push('foreign-image:' + ok + ':' + code));
    foreign.composition.updateText.call(c, 'title', 'x',
        (ok, code) => results.push('borrowed-text:' + ok + ':' + code));
    foreign.element.updateComposition.call(saved.element, c, 2,
        (ok, report, code) => results.push('borrowed-bind:' + ok + ':' + code));
  })())");
  ASSERT_TRUE(RunUntil("saved.results.length === 3"))
      << Eval("saved.results.join()");
  EXPECT_EQ(
      "borrowed-bind:false:HostMismatch,borrowed-text:false:HostMismatch,"
      "foreign-image:false:HostMismatch",
      Eval("saved.results.sort().join()"));

  // This page's queue continues, and request 2 was never registered.
  Eval(R"(
    saved.composition.updateImage('image_0', saved.image, done('image'));
    bind('bind', saved.element, saved.composition, 1);
  )");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  EXPECT_EQ("image:true:,bind:true:", Eval("events.join()"));
  EXPECT_EQ("composition:true:,image:true:",
            EvalInOtherPage("events.sort().join()"));
}

TEST_F(PreloadNapiTest, AlphaPlayerBindingFailsWithoutItsMainVideo) {
  // Desktop builds cannot prepare video, so the main video always fails here.
  char directory[] = "/tmp/animax_preload_napi_unittest.XXXXXX";
  ASSERT_NE(nullptr, mkdtemp(directory));
  const std::string config = std::string(directory) + "/config.json";
  std::ofstream(config) << kAlphaConfig;
  Eval("load('alpha', 'composition', 'file://" + std::string(directory) + "')");
  const bool loaded = RunUntil("events.length === 1");
  std::remove(config.c_str());
  rmdir(directory);
  ASSERT_TRUE(loaded);
  ASSERT_EQ("alpha:true:", Eval("events[0]"));

  // Preparation reports the failure and succeeds.
  Eval(R"(
    events.length = 0;
    saved.alpha.preloadAssets(false, (ok, report, code) => {
      saved.report = report;
      events.push('preload:' + ok + ':' + code);
    });
  )");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  EXPECT_EQ("preload:true:", Eval("events[0]"));
  EXPECT_EQ("true",
            Eval("summary(saved.report).startsWith('|video/0/prepare/')"))
      << Eval("summary(saved.report)");

  // Binding needs the model that the main video builds.
  auto player = MakePlayer();
  Eval("bind('bind', AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + "), saved.alpha, 1)");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  EXPECT_EQ("bind:false:PreparationFailed", Eval("events[1]"));
  EXPECT_EQ("true", Eval("summary(saved.bind).startsWith('|video/0/prepare/')"))
      << Eval("summary(saved.bind)");
}

TEST_F(PreloadNapiTest, LayerCallsFailBeforeACompositionIsInstalled) {
  auto player = MakePlayer();
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  Eval(R"(
    saved.element.getLayerBounds('title', 0, (ok) => events.push('bounds:' + ok));
    saved.element.getLayerBounds('', 0, (ok) => events.push('unnamed:' + ok));
    saved.element.getLayerProperty(4, 'title', (ok, value) => {
      events.push('position:' + ok + ':' + value);
    });
    saved.element.updateLayerProperty(
        4, 'title', {pointX: 1, pointY: 2}, done('move'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 4")) << Eval("events.join()");
  // Updates report EnvInvalid (5) without a composition.
  EXPECT_EQ("bounds:false,move:false:5,position:false:undefined,unnamed:false",
            Eval("events.sort().join()"));
}

TEST_F(PreloadNapiTest, LayersOfTheBoundCompositionCanBeReadAndEdited) {
  LoadCompositionAndImage();
  auto player = MakePlayer();
  player->CreateSurface([]() -> std::unique_ptr<AnimaXSurface> {
    return std::make_unique<SoftwareSurface>();
  });
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  Eval("bind('bind', saved.element, saved.composition, 1)");
  ASSERT_TRUE(RunUntil("events.length === 1")) << Eval("events.join()");
  ASSERT_EQ("bind:true:", Eval("events[0]"));

  auto query = [this](const std::string& call) {
    Eval("events.length = 0; saved.element." + call);
    EXPECT_TRUE(RunUntil("events.length === 1")) << call;
    return Eval("events[0]");
  };
  const std::string position =
      "getLayerProperty(4, 'title', (ok, value) => "
      "events.push(ok + ':' + JSON.stringify(value)))";
  EXPECT_EQ("true:{\"x\":0,\"y\":0,\"z\":0}", query(position));
  // Only the position can be read, and only from an existing layer.
  EXPECT_EQ("false:undefined",
            query("getLayerProperty(2, 'title', (ok, value) => "
                  "events.push(ok + ':' + JSON.stringify(value)))"));
  EXPECT_EQ("false:undefined",
            query("getLayerProperty(4, 'missing', (ok, value) => "
                  "events.push(ok + ':' + JSON.stringify(value)))"));
  EXPECT_EQ("true", query("getLayerBounds('title', 0, (ok, x, y, w, h) => "
                          "events.push(String(ok)))"));
  EXPECT_EQ("false", query("getLayerBounds('missing', 1, (ok) => "
                           "events.push(String(ok)))"));

  // A moved layer reports its new position.
  EXPECT_EQ("move:true:0",
            query("updateLayerProperty(4, 'title', {pointX: 30, pointY: 40}, "
                  "done('move'))"));
  EXPECT_EQ("true:{\"x\":30,\"y\":40,\"z\":0}", query(position));

  // Each kind of value reaches the layer: a color as a hex string or a
  // number, a number, a string and a boolean.
  const char* updates[] = {
      "103, 'title', {stringValue: '#FF0000'}",
      "103, 'title', {doubleValue: 4278190335}",
      "6, 'title', {doubleValue: 45}",
      "101, 'title', {stringValue: 'new'}",
      "1, 'title', {boolValue: false}",
  };
  for (const char* update : updates) {
    EXPECT_EQ("update:true:0", query(std::string("updateLayerProperty(") +
                                     update + ", done('update'))"))
        << update;
  }
  // A value with no field is invalid (9).
  EXPECT_EQ("empty:false:9",
            query("updateLayerProperty(6, 'title', {}, done('empty'))"));

  EXPECT_EQ("none", Eval("thrown(() => saved.element.play())"));
}

TEST_F(PreloadNapiTest, ResourcesCannotBeSetOnACompositionPlayer) {
  auto player = MakePlayer();
  Eval("saved.element = AnimaXPreload.getCompositionElement(" +
       ElementArguments(*player) + ")");
  // Resources come from the bound composition, so writes report
  // SourceConflict (14).
  Eval(R"(
    saved.element.setResourceProperty(
        2, 'image_0', {stringValue: 'b.png'}, done('set'));
    saved.element.submitResourcePropertiesUpdate(done('submit'));
  )");
  ASSERT_TRUE(RunUntil("events.length === 2")) << Eval("events.join()");
  EXPECT_EQ("set:false:14,submit:false:14", Eval("events.sort().join()"));

  // A page whose host is gone is not called back.
  host_->Invalidate();
  Eval("saved.element.submitResourcePropertiesUpdate(done('late'))");
  RunAll();
  EXPECT_EQ("2", Eval("events.length"));
}

}  // namespace animax
}  // namespace lynx
