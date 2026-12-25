// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/preload/preloaded_composition.h"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <mutex>

#include "include/player/animax_player.h"
#include "include/player/animax_player_builder.h"
#include "include/player/composition_binding.h"
#include "src/base/thread/task_runner.h"
#include "src/model/layer_model.h"
#include "src/model/value/document_data.h"
#include "src/parser/composition_parser.h"
#include "src/resource/asset/font_asset.h"
#include "src/resource/asset/image_asset.h"
#include "src/resource/loader/lambda_loader.h"
#include "src/resource/preload/preload_test.h"
#include "src/testing/font_test_data.h"
#include "testing/gtest_expectation.h"

namespace lynx {
namespace animax {
namespace {

#define TEXT_LAYER(index, name)                                             \
  R"({"ddd":0,"ind":)" #index R"(,"ty":5,"nm":")" name R"(","sr":1,)"       \
  R"("ks":{"o":{"a":0,"k":100},"r":{"a":0,"k":0},"p":{"a":0,"k":[0,0,0]},)" \
  R"("a":{"a":0,"k":[0,0,0]},"s":{"a":0,"k":[100,100,100]}},)"              \
  R"("t":{"d":{"k":[{"s":{"t":"old","f":"Font-A","s":10,"j":0,"tr":0,)"     \
  R"("lh":12,"ls":0,"fc":[0,0,0]},"t":0}]},"m":{"g":1,"a":{"a":0,)"         \
  R"("k":[0,0]}},"a":[]},"ip":0,"op":60,"st":0,"bm":0})"

#define PRECOMP_LAYER(index, ref)                                     \
  R"({"ddd":0,"ind":)" #index R"(,"ty":0,"nm":"pre","refId":")" ref   \
  R"(","sr":1,"ks":{"o":{"a":0,"k":100},"r":{"a":0,"k":0},)"          \
  R"("p":{"a":0,"k":[0,0,0]},"a":{"a":0,"k":[0,0,0]},)"               \
  R"("s":{"a":0,"k":[100,100,100]}},"w":100,"h":100,"ip":0,"op":60,)" \
  R"("st":0,"bm":0})"

// An image, an audio, a font, a video with no declared regions, and "title"
// text layers at the top level, in a used precomp and in an unused precomp.
constexpr char kTemplate[] =
    R"({"v":"5.7.4","fr":30,"ip":0,"op":60,"w":100,"h":100,"ddd":0,)"
    R"("assets":[)"
    R"({"id":"image_0","w":2,"h":2,"u":"https://example.com/","p":"a.png","e":0},)"
    R"({"id":"audio_0","u":"https://example.com/","p":"a.mp3"},)"
    R"({"id":"used","layers":[)" TEXT_LAYER(
        1,
        "title") R"(]},)"
                 R"({"id":"unused","layers":[)" TEXT_LAYER(
                     1,
                     "title") R"(]}],)"
                              R"("videos":[{"id":"video_0","u":"https://example.com/","p":"v.mp4"}],)"
                              R"("fonts":{"list":[{"origin":3,"fName":"Font-A","fFamily":"A",)"
                              R"("fStyle":"Regular","ascent":75,"fPath":"https://example.com/old.ttf"}]},)"
                              R"("layers":[)" TEXT_LAYER(1, "title") R"(,)" PRECOMP_LAYER(
                                  2, "used") R"(],"markers":[]})";

// A used "title" text layer without text data.
constexpr char kBrokenTextTemplate[] =
    R"({"v":"5.7.4","fr":30,"ip":0,"op":60,"w":100,"h":100,"ddd":0,)"
    R"("assets":[{"id":"used","layers":[{"ddd":0,"ind":1,"ty":5,)"
    R"("nm":"title","ip":0,"op":60,"st":0}]}],)"
    R"("fonts":{"list":[{"origin":3,"fName":"Font-A","fFamily":"A",)"
    R"("fStyle":"Regular","ascent":75,"fPath":"https://example.com/old.ttf"}]},)"
    R"("layers":[)" TEXT_LAYER(1, "title") R"(,)" PRECOMP_LAYER(
        2, "used") R"(],"markers":[]})";

constexpr uint32_t kPixel = 0;

// Desktop builds have no audio backend, so AudioAsset::Make returns null.
class TestAudio : public AudioAsset {
 public:
  static std::shared_ptr<TestAudio> Make(std::string id) {
    return std::make_shared<TestAudio>(
        AudioAssetModel{std::move(id), "https://example.com/", "b.mp3"});
  }
  explicit TestAudio(AudioAssetModel model) : AudioAsset(std::move(model)) {}
  void LoadLocal(const std::string&) override {}
};

// Parses with audio enabled and fills each audio slot, which the parser leaves
// null on desktop.
std::shared_ptr<CompositionModel> Parse(const char* json) {
  auto model = CompositionParser::Parse(json, std::strlen(json), 1.f, true);
  for (auto& [id, audio] : model->GetAudios()) audio = TestAudio::Make(id);
  return model;
}

// The memory a composition counts besides transferred images and fonts.
int64_t MediaBytes(CompositionModel& model) {
  int64_t bytes = 0;
  for (const auto& [id, audio] : model.GetAudios())
    if (audio) bytes += audio->GetMemoryUsageBytes();
  for (const auto& [id, video] : model.GetVideos())
    if (video) bytes += video->GetMemoryUsageBytes();
  return bytes;
}

// Reports the given size and frame rate as if the video had been prepared.
class PreparedVideo : public VideoAsset {
 public:
  static std::shared_ptr<PreparedVideo> Make(int32_t width, int32_t height) {
    auto video =
        std::shared_ptr<PreparedVideo>(new PreparedVideo(VideoAssetModel{}));
    video->video_width_ = width;
    video->video_height_ = height;
    video->frame_rate_ = 24.f;
    video->is_valid_ = true;
    return video;
  }
  bool PrepareFrameData(const std::string&) override { return true; }
  int32_t GetFrameCount() const override { return 48; }

 private:
  using VideoAsset::VideoAsset;
};

// Texts of every text keyframe in the given layers, in layer order.
std::vector<std::string> Texts(const LayerModelList& layers) {
  std::vector<std::string> texts;
  for (const auto& layer : layers) {
    if (!layer || layer->GetLayerType() != LayerType::kText ||
        !layer->GetText())
      continue;
    for (const auto& frame : layer->GetText()->GetKeyframes()) {
      texts.push_back(
          static_cast<DocumentData*>(frame->GetStartValue<Value>())->GetText());
    }
  }
  return texts;
}

}  // namespace

TEST_F(PreloadTest, ReplacingAnImageMovesItsDataAndMemory) {
  auto composition = MakeComposition(Parse(kTemplate));
  auto image =
      MakeImage(Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr),
                {.uri_info = {.uri = "https://example.com/b.png"}}, 40);
  ASSERT_TRUE(composition->Replace("image_0", *image, Allow()).IsSuccess());
  EXPECT_EQ(PreloadState::kConsumed, image->State());
  EXPECT_EQ(0, image->MemoryUsage());
  EXPECT_FALSE(HoldsData(*image));
  EXPECT_EQ(40 + MediaBytes(*ModelOf(*composition)),
            composition->MemoryUsage());
  auto& slot = *ModelOf(*composition)->GetImages().at("image_0");
  EXPECT_TRUE(slot.HasBitmap());

  // A consumed asset cannot be used again.
  auto again = composition->Replace("image_0", *image, Allow());
  EXPECT_EQ("Consumed", again.code);
}

TEST_F(PreloadTest, AFailedReplacementChangesNothing) {
  auto composition = MakeComposition(Parse(kTemplate));
  auto make_image = [] {
    return MakeImage(Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr), {}, 8);
  };
  auto image = make_image();
  EXPECT_EQ("ResourceNotFound",
            composition->Replace("missing", *image, Allow()).code);
  EXPECT_EQ("ResourceTypeMismatch",
            composition->Replace("video_0", *image, Allow()).code);
  EXPECT_EQ("InvalidArgument", composition->Replace(" ", *image, Allow()).code);
  EXPECT_EQ("EnvironmentUnavailable",
            composition
                ->Replace("image_0", *image,
                          {[] { return true; }, [] { return false; }})
                .code);
  EXPECT_EQ(PreloadState::kAvailable, image->State());
  EXPECT_TRUE(HoldsData(*image));
  EXPECT_EQ(8, image->MemoryUsage());
  EXPECT_FALSE(ModelOf(*composition)->GetImages().at("image_0")->HasBitmap());
  EXPECT_EQ(0, composition->MemoryUsage());

  image->Dispose();
  EXPECT_EQ("Destroyed", composition->Replace("image_0", *image, Allow()).code);
  composition->Dispose();
  auto fresh = make_image();
  EXPECT_EQ("Destroyed", composition->Replace("image_0", *fresh, Allow()).code);
  EXPECT_EQ(PreloadState::kAvailable, fresh->State());
}

TEST_F(PreloadTest, AWithdrawnReplacementIsAbandonedBeforeAnyCheck) {
  auto composition = MakeComposition(Parse(kTemplate));
  auto image =
      MakeImage(Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr), {}, 8);
  bool host_checked = false;
  PreloadChecks withdrawn{[] { return false; },
                          [&host_checked] {
                            host_checked = true;
                            return true;
                          }};
  // Even an invalid ID reports nothing once the caller has withdrawn.
  EXPECT_TRUE(composition->Replace(" ", *image, withdrawn).IsAbandoned());
  EXPECT_TRUE(composition->Replace("image_0", *image, withdrawn).IsAbandoned());
  EXPECT_TRUE(composition->UpdateText("title", "new", withdrawn).IsAbandoned());
  EXPECT_FALSE(host_checked);
  EXPECT_EQ(PreloadState::kAvailable, image->State());
  EXPECT_FALSE(ModelOf(*composition)->GetImages().at("image_0")->HasBitmap());
}

TEST_F(PreloadTest, ReplacingAFontKeepsTheTemplateNameAndUsesTheNewSource) {
  auto composition = MakeComposition(Parse(kTemplate));
  auto old_font = ModelOf(*composition)->GetFonts().at("Font-A");
  auto font = MakeFont(MakeTestFontData(), "https://example.com/new.ttf", 64);
  ASSERT_TRUE(composition->Replace("Font-A", *font, Allow()).IsSuccess());
  const auto& replaced = ModelOf(*composition)->GetFonts().at("Font-A");
  EXPECT_NE(old_font, replaced);
  EXPECT_EQ("Font-A", replaced->Model().name);
  EXPECT_EQ("https://example.com/new.ttf", replaced->Model().path);
  EXPECT_EQ(FontPathOrigin::kFontUrl, replaced->Model().path_origin);
  EXPECT_EQ("https://example.com/old.ttf", old_font->Model().path);
  EXPECT_TRUE(FontUriOf(*font).empty());
  EXPECT_EQ(64 + MediaBytes(*ModelOf(*composition)),
            composition->MemoryUsage());
}

TEST_F(PreloadTest, ReplacingAudioRenamesItToTheSlot) {
  auto composition = MakeComposition(Parse(kTemplate), nullptr, true);
  auto audio = TestAudio::Make("other");
  auto asset = MakeAudio(audio);
  ASSERT_TRUE(composition->Replace("audio_0", *asset, Allow()).IsSuccess());
  const auto& slot = ModelOf(*composition)->GetAudios().at("audio_0");
  EXPECT_EQ(audio, slot);
  EXPECT_EQ("audio_0", slot->Model().id);
  EXPECT_EQ("b.mp3", slot->Model().file_name);
}

TEST_F(PreloadTest, AJsonVideoSlotKeepsItsDeclaredRegionsAcrossReplacements) {
  auto composition = MakeComposition(Parse(kTemplate));
  auto first = MakeVideo(PreparedVideo::Make(1920, 1080));
  ASSERT_TRUE(composition->Replace("video_0", *first, Allow()).IsSuccess());
  // The first replacement derived its regions from 1920x1080. They must not
  // constrain a smaller video in the same slot.
  auto second = MakeVideo(PreparedVideo::Make(1280, 720));
  auto result = composition->Replace("video_0", *second, Allow());
  EXPECT_TRUE(result.IsSuccess()) << result.code << ": " << result.message;
  EXPECT_EQ(PreloadState::kConsumed, second->State());
}

TEST_F(PreloadTest, AlphaPlayerAudioWaitsForTheVideoToBuildTheModel) {
  auto config = std::make_shared<AlphaPlayerConfig>(
      AlphaPlayerConfig{.video_path = "https://example.com/v.mp4"});
  auto composition = MakeComposition(nullptr, config, true);
  auto audio = MakeAudio(TestAudio::Make("other"));
  ASSERT_TRUE(composition->Replace("1", *audio, Allow()).IsSuccess());
  EXPECT_EQ(nullptr, ModelOf(*composition));
  ASSERT_NE(nullptr, PendingAudioOf(*composition));

  // Image IDs are not AlphaPlayer slots; "0" is a video slot.
  auto image =
      MakeImage(Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr), {}, 8);
  EXPECT_EQ("ResourceTypeMismatch",
            composition->Replace("0", *image, Allow()).code);
  EXPECT_EQ("ResourceNotFound",
            composition->Replace("2", *image, Allow()).code);

  auto video = MakeVideo(PreparedVideo::Make(64, 32));
  ASSERT_TRUE(composition->Replace("0", *video, Allow()).IsSuccess());
  auto* model = ModelOf(*composition);
  ASSERT_NE(nullptr, model);
  EXPECT_EQ(nullptr, PendingAudioOf(*composition));
  EXPECT_EQ(1u, model->GetVideos().count("0"));
  EXPECT_EQ(1u, model->GetAudios().count("1"));
}

TEST_F(PreloadTest, AnInvalidAlphaPlayerRegionChangesNothing) {
  auto config = std::make_shared<AlphaPlayerConfig>(
      AlphaPlayerConfig{.video_path = "https://example.com/v.mp4",
                        .rgb_frame = {0, 0, 128, 32},
                        .alpha_frame = {128, 0, 128, 32}});
  auto composition = MakeComposition(nullptr, config);
  auto video = MakeVideo(PreparedVideo::Make(64, 32));
  EXPECT_EQ("InvalidVideoRegion",
            composition->Replace("0", *video, Allow()).code);
  EXPECT_EQ(nullptr, ModelOf(*composition));
  EXPECT_EQ(PreloadState::kAvailable, video->State());
  EXPECT_TRUE(HoldsData(*video));
}

TEST_F(PreloadTest, UpdateTextEditsEveryUsedMatchingLayer) {
  auto composition = MakeComposition(Parse(kTemplate));
  auto* model = ModelOf(*composition);
  ASSERT_TRUE(composition->UpdateText("title", "new", Allow()).IsSuccess());
  EXPECT_EQ(std::vector<std::string>{"new"}, Texts(model->GetLayers()));
  EXPECT_EQ(std::vector<std::string>{"new"},
            Texts(model->GetPrecomps().at("used")));
  EXPECT_EQ(std::vector<std::string>{"old"},
            Texts(model->GetPrecomps().at("unused")));

  // An empty string is valid text.
  ASSERT_TRUE(composition->UpdateText("title", "", Allow()).IsSuccess());
  EXPECT_EQ(std::vector<std::string>{""}, Texts(model->GetLayers()));

  EXPECT_EQ("ResourceNotFound",
            composition->UpdateText("subtitle", "x", Allow()).code);
  EXPECT_EQ("InvalidArgument",
            composition->UpdateText("\t", "x", Allow()).code);
  composition->Dispose();
  EXPECT_EQ("Destroyed", composition->UpdateText("title", "x", Allow()).code);
}

TEST_F(PreloadTest, UpdateTextChangesNoLayerWhenOneMatchIsInvalid) {
  auto composition = MakeComposition(Parse(kBrokenTextTemplate));
  auto result = composition->UpdateText("title", "new", Allow());
  EXPECT_EQ("PreparationFailed", result.code);
  EXPECT_EQ(std::vector<std::string>{"old"},
            Texts(ModelOf(*composition)->GetLayers()));
}

TEST_F(PreloadTest, DisposeReleasesTheModelAndMemory) {
  auto composition = MakeComposition(Parse(kTemplate));
  auto image =
      MakeImage(Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr), {}, 8);
  ASSERT_TRUE(composition->Replace("image_0", *image, Allow()).IsSuccess());
  composition->Dispose();
  EXPECT_EQ(PreloadState::kDisposed, composition->State());
  EXPECT_EQ(0, composition->MemoryUsage());
  EXPECT_EQ(nullptr, ModelOf(*composition));
}

TEST_F(PreloadTest, LoadParsesTheModelAndKeepsTheSourceOptions) {
  // A ZIP is extracted into `unzipped`, which holds the template's JSON.
  char folder[] = "/tmp/animax-preload-XXXXXX";
  ASSERT_NE(nullptr, mkdtemp(folder));
  const std::string unzipped = folder;
  const std::string json = unzipped + "/data.json";
  FILE* file = std::fopen(json.c_str(), "w");
  ASSERT_NE(nullptr, file);
  std::fclose(file);
  auto loader = MakeLambdaLoader<ResourceRequest, ResourceResponse>(
      [](ResourceRequest request, auto callback) {
        if (request.type == ResourceRequestType::kDownloadToLocal) {
          callback({.payload = MakePathResourcePayload("/tmp/a.zip")}, {});
          return;
        }
        if (request.uri_info.uri.find("bad.json") != std::string::npos) {
          static constexpr char kBad[] = "{";
          callback({.payload = MakeRawDataResourcePayload(RawData::MakeRawData(
                        kBad, std::strlen(kBad), nullptr, nullptr))},
                   {});
          return;
        }
        if (request.uri_info.uri.find("offline") != std::string::npos) {
          callback({}, {.code = kUserDefined, .message = "offline"});
          return;
        }
        callback({.payload = MakeRawDataResourcePayload(RawData::MakeRawData(
                      kTemplate, std::strlen(kTemplate), nullptr, nullptr))},
                 {});
      });
  // Extraction moved away from the ZIP, so the ZIP's folder is reported.
  auto unzip_loader = MakeLambdaLoader<UnzipRequest, UnzipResponse>(
      [unzipped](UnzipRequest request, auto callback) {
        callback({.path = unzipped, .zip_parent = "/data/packages"}, {});
      });
  auto load = [&loader, &unzip_loader](std::string uri) {
    auto done = GTestExpectation::Make();
    auto result = std::make_shared<
        std::pair<std::shared_ptr<PreloadedComposition>, PreloadError>>();
    GetAnimaXResourceThread()->PostTask([&, uri, done, result] {
      PreloadedComposition::Load(
          uri,
          {.enable_audio = true,
           .image_folder = "images/",
           .src_polyfill = {{"image_0", "https://example.com/c.png"}}},
          loader, unzip_loader, 2.f,
          [done, result](std::shared_ptr<PreloadedComposition> composition,
                         PreloadError error) {
            *result = {std::move(composition), std::move(error)};
            done->Fulfill();
          });
    });
    EXPECT_FALSE(done->Wait());
    return std::move(*result);
  };

  auto [composition, error] = load("https://example.com/dir/a.json");
  ASSERT_TRUE(error.IsSuccess()) << error.code << ": " << error.message;
  ASSERT_NE(nullptr, composition);
  EXPECT_EQ(PreloadState::kAvailable, composition->State());
  EXPECT_EQ(0, composition->MemoryUsage());
  ASSERT_NE(nullptr, ModelOf(*composition));
  EXPECT_EQ(1u, ModelOf(*composition)->GetAudios().count("audio_0"));
  const auto& source = SourceOf(*composition);
  EXPECT_EQ("https://example.com/dir/a.json", source.main_uri);
  EXPECT_EQ("images/", source.image_folder);
  EXPECT_EQ("https://example.com/c.png", source.polyfill.at("image_0"));

  // Relative paths with ".." in an extracted ZIP resolve against zip_parent.
  auto [zipped, zip_error] = load("https://example.com/dir/a.zip");
  std::remove(json.c_str());
  rmdir(folder);
  ASSERT_TRUE(zip_error.IsSuccess())
      << zip_error.code << ": " << zip_error.message;
  ASSERT_NE(nullptr, zipped);
  EXPECT_EQ(unzipped, SourceOf(*zipped).base_uri);
  EXPECT_EQ("/data/packages", SourceOf(*zipped).zip_parent);

  EXPECT_EQ("ParseFailed", load("https://example.com/bad.json").second.code);
  auto offline = load("https://example.com/offline.json");
  EXPECT_EQ(nullptr, offline.first);
  EXPECT_EQ("LoadFailed", offline.second.code);
}

namespace {

// An image whose path is the src polyfill placeholder.
constexpr char kPolyfillTemplate[] =
    R"({"v":"5.7.4","fr":30,"ip":0,"op":60,"w":100,"h":100,"ddd":0,)"
    R"("assets":[{"id":"image_0","w":2,"h":2,"u":"","p":"%s","e":0}],)"
    R"("layers":[],"markers":[]})";

constexpr uint32_t kPixels[4] = {};

const char* TypeName(ResourceType type) {
  switch (type) {
    case ResourceType::kImage:
      return "image";
    case ResourceType::kFont:
      return "font";
    case ResourceType::kVideo:
      return "video";
    case ResourceType::kAudio:
      return "audio";
    default:
      return "unknown";
  }
}

// For example "ok[image/image_0] failed[video/video_0:load:LoadFailed]".
std::string Describe(const PreloadAssetReport& report) {
  std::string text = "ok[";
  for (const auto& item : report.successes) {
    if (&item != &report.successes.front()) text += ",";
    text += std::string(TypeName(item.type)) + "/" + item.id;
  }
  text += "] failed[";
  for (const auto& item : report.failures) {
    if (&item != &report.failures.front()) text += ",";
    text += std::string(TypeName(item.type)) + "/" + item.id + ":" +
            item.stage + ":" + item.code;
  }
  return text + "]";
}

// Serves PNG images as 2x2 bitmaps and TTF fonts as the test font, or fails
// fonts with font_error. Other assets, such as videos, fail to load.
struct Assets {
  struct Seen {
    std::mutex mutex;
    std::vector<ResourceRequest> requests;
  };
  std::shared_ptr<Seen> seen = std::make_shared<Seen>();
  uint32_t font_error = 0;

  ResourceLoaderPtr Loader() const {
    return MakeLambdaLoader<ResourceRequest, ResourceResponse>(
        [seen = seen, font_error = font_error](ResourceRequest request,
                                               auto callback) {
          const auto uri = request.uri_info.uri;
          {
            std::lock_guard<std::mutex> lock(seen->mutex);
            seen->requests.push_back(std::move(request));
          }
          const bool font = uri.find(".ttf") != std::string::npos;
          if (uri.find(".png") != std::string::npos) {
            callback({.payload = MakeBitmapResourcePayload(
                          Bitmap::MakeRGBA(2, 2, kPixels, nullptr, nullptr))},
                     {});
          } else if (font && !font_error) {
            callback(
                {.payload = MakeRawDataResourcePayload(MakeTestFontData())},
                {});
          } else {
            callback({}, {.code = font ? font_error : kUserDefined,
                          .message = "offline"});
          }
        });
  }

  std::vector<std::string> Uris() const {
    std::lock_guard<std::mutex> lock(seen->mutex);
    std::vector<std::string> uris;
    for (const auto& request : seen->requests)
      uris.push_back(request.uri_info.uri);
    return uris;
  }
};

PreloadChecks AllowAll() {
  return {[] { return true; }, [] { return true; }};
}

// Hands the loader to the composition and counts how often it is asked.
PreloadHooks Hooks(ResourceLoaderPtr loader,
                   std::shared_ptr<std::atomic<int>> asked = nullptr,
                   PreloadChecks checks = AllowAll()) {
  return {[loader, asked](PreloadHooks::LoaderCallback callback) {
            if (asked) ++*asked;
            callback(loader, {});
          },
          std::move(checks)};
}

struct Prepared {
  PreloadAssetReport report;
  PreloadError error;
};

Prepared PrepareOn(const std::shared_ptr<PreloadedComposition>& composition,
                   bool retry_failed, PreloadHooks hooks) {
  auto done = GTestExpectation::Make();
  auto result = std::make_shared<Prepared>();
  GetAnimaXResourceThread()->PostTask([composition, retry_failed, hooks, done,
                                       result]() mutable {
    composition->PrepareDefaultAssets(
        retry_failed, std::move(hooks),
        [done, result](PreloadAssetReport report, PreloadError error) {
          EXPECT_TRUE(GetAnimaXResourceThread()->RunsTasksOnCurrentThread());
          *result = {std::move(report), std::move(error)};
          done->Fulfill();
        });
  });
  EXPECT_FALSE(done->Wait()) << "Preparation did not complete";
  return std::move(*result);
}

// The Player only compares hosts by owner and never uses one, so the tests
// stand in for the host the NAPI layer defines.
std::shared_ptr<PreloadHost> MakeOwner() {
  auto anchor = std::make_shared<int>(0);
  return std::shared_ptr<PreloadHost>(
      anchor, reinterpret_cast<PreloadHost*>(anchor.get()));
}

// A composition-mode player whose host stays valid. Destroyed with the test,
// as a component destroys its player.
struct TestPlayer {
  explicit TestPlayer(const std::shared_ptr<PreloadHost>& owner,
                      float scale = 1.f)
      : player(AnimaXPlayerBuilder().SetScale(scale).Build()) {
    player->SetCompositionMode(true);
    player->SetCompositionHost(owner, [](std::function<void()> commit) {
      commit();
      return true;
    });
  }
  ~TestPlayer() { player->Destroy(); }
  std::shared_ptr<AnimaXPlayer> player;
};

// Registers request `id` as updateComposition does, binds on the Resource
// thread, and returns what was reported, in order: "prepared:<report>" and
// "result:<success>:<code>". The result's message goes to `message`.
std::vector<std::string> BindOn(
    const std::shared_ptr<PreloadedComposition>& composition,
    const std::shared_ptr<AnimaXPlayer>& player,
    const std::shared_ptr<PreloadHost>& owner, PreloadHooks hooks, uint64_t id,
    std::string* message = nullptr) {
  struct Events {
    std::mutex mutex;
    std::vector<std::string> list;
    std::string message;
    void Add(std::string event) {
      std::lock_guard<std::mutex> lock(mutex);
      list.push_back(std::move(event));
    }
  };
  auto events = std::make_shared<Events>();
  auto done = GTestExpectation::Make();
  auto request = player->BeginCompositionBinding(
      player->GetInstanceToken(), id,
      [events, done](bool success, std::string code, std::string message) {
        events->Add("result:" + std::string(success ? "true" : "false") + ":" +
                    code);
        {
          std::lock_guard<std::mutex> lock(events->mutex);
          events->message = std::move(message);
        }
        done->Fulfill();
      });
  GetAnimaXResourceThread()->PostTask(
      [composition, player, owner, hooks, request, events]() mutable {
        composition->Bind(player, request, owner, std::move(hooks),
                          [events](PreloadAssetReport report) {
                            events->Add("prepared:" + Describe(report));
                          });
      });
  EXPECT_FALSE(done->Wait()) << "Binding did not complete";
  std::lock_guard<std::mutex> lock(events->mutex);
  if (message) *message = events->message;
  return events->list;
}

}  // namespace

TEST_F(PreloadTest, PreparationFillsTheTemplateAndReportsEachAsset) {
  auto composition =
      MakeComposition(Parse(kTemplate), nullptr, false, 1.f,
                      {.main_uri = "https://example.com/dir/a.json"});
  const auto media_bytes = MediaBytes(*ModelOf(*composition));
  Assets assets;
  auto prepared = PrepareOn(composition, false, Hooks(assets.Loader()));
  ASSERT_TRUE(prepared.error.IsSuccess()) << prepared.error.message;
  // Audio is not prepared unless the composition enables it.
  EXPECT_EQ(
      "ok[image/image_0,font/Font-A] failed[video/video_0:load:LoadFailed]",
      Describe(prepared.report));
  EXPECT_EQ((std::vector<std::string>{"https://example.com/a.png",
                                      "https://example.com/old.ttf",
                                      "https://example.com/v.mp4"}),
            assets.Uris());
  // The same request src/json loading builds, keyed by the template's ID.
  const auto& request = assets.seen->requests.front();
  EXPECT_EQ(ResourceRequestType::kLoadBitmap, request.type);
  EXPECT_EQ(2u, request.width);
  EXPECT_EQ(2u, request.height);
  EXPECT_EQ("image_0", request.id);
  EXPECT_EQ("https://example.com/dir/a.json", request.main_uri);

  auto& image = *ModelOf(*composition)->GetImages().at("image_0");
  EXPECT_TRUE(image.IsLoaded());
  // Recovery must repeat the request that decoded the bitmap.
  EXPECT_EQ("https://example.com/a.png", image.ReloadRequest().uri_info.uri);
  EXPECT_TRUE(ModelOf(*composition)->GetFonts().at("Font-A")->IsLoaded());
  EXPECT_GT(composition->MemoryUsage(), media_bytes);
  EXPECT_EQ(PreloadState::kAvailable, composition->State());
}

TEST_F(PreloadTest, PreparationKeepsAFailureUntilRetriedOrReplaced) {
  auto composition = MakeComposition(Parse(kTemplate));
  Assets assets;
  auto asked = std::make_shared<std::atomic<int>>(0);
  PrepareOn(composition, false, Hooks(assets.Loader(), asked));
  ASSERT_EQ(3u, assets.Uris().size());

  // Ready assets are skipped and the failure is kept, so there is nothing to
  // load and the host is not asked.
  auto again = PrepareOn(composition, false, Hooks(assets.Loader(), asked));
  EXPECT_TRUE(again.error.IsSuccess());
  EXPECT_EQ(
      "ok[image/image_0,font/Font-A] failed[video/video_0:load:LoadFailed]",
      Describe(again.report));
  EXPECT_EQ(1, asked->load());
  EXPECT_EQ(3u, assets.Uris().size());

  auto retried = PrepareOn(composition, true, Hooks(assets.Loader(), asked));
  EXPECT_EQ(Describe(again.report), Describe(retried.report));
  ASSERT_EQ(4u, assets.Uris().size());
  EXPECT_EQ("https://example.com/v.mp4", assets.Uris().back());

  // A replacement makes the asset ready, so its old failure is dropped.
  auto video = MakeVideo(PreparedVideo::Make(1920, 1080));
  ASSERT_TRUE(composition->Replace("video_0", *video, Allow()).IsSuccess());
  EXPECT_EQ(
      "ok[image/image_0,font/Font-A,video/video_0] failed[]",
      Describe(
          PrepareOn(composition, false, Hooks(assets.Loader(), asked)).report));
  EXPECT_EQ(4u, assets.Uris().size());
}

TEST_F(PreloadTest, PreparationRecordsHowEachAssetFailed) {
  // The placeholder resolves only through the composition's own polyfill.
  auto unresolved = MakeComposition(Parse(kPolyfillTemplate));
  Assets assets;
  EXPECT_EQ(
      "ok[] failed[image/image_0:resolve:LoadFailed]",
      Describe(PrepareOn(unresolved, false, Hooks(assets.Loader())).report));
  EXPECT_TRUE(assets.Uris().empty());
  auto polyfilled =
      MakeComposition(Parse(kPolyfillTemplate), nullptr, false, 1.f,
                      {.polyfill = {{"image_0", "https://example.com/c.png"}}});
  EXPECT_EQ(
      "ok[image/image_0] failed[]",
      Describe(PrepareOn(polyfilled, false, Hooks(assets.Loader())).report));

  // A page that cannot load fonts reports the font as unsupported.
  auto composition = MakeComposition(Parse(kTemplate));
  Assets no_fonts;
  no_fonts.font_error = kNoSuchLoader;
  EXPECT_EQ(
      "ok[image/image_0] failed[font/Font-A:load:UnsupportedCapability,"
      "video/video_0:load:LoadFailed]",
      Describe(PrepareOn(composition, false, Hooks(no_fonts.Loader())).report));
}

TEST_F(PreloadTest, PreparationChecksThePageAndCanBeWithdrawn) {
  Assets assets;
  auto asked = std::make_shared<std::atomic<int>>(0);
  auto composition = MakeComposition(Parse(kTemplate));
  auto left = PrepareOn(composition, false,
                        Hooks(assets.Loader(), asked,
                              {[] { return true; }, [] { return false; }}));
  EXPECT_EQ("EnvironmentUnavailable", left.error.code);
  EXPECT_EQ(0, asked->load());

  PreloadHooks failing{[](PreloadHooks::LoaderCallback callback) {
                         callback(nullptr, "The page has exited");
                       },
                       AllowAll()};
  auto no_loader = PrepareOn(composition, false, std::move(failing));
  EXPECT_EQ("EnvironmentUnavailable", no_loader.error.code);
  EXPECT_EQ("The page has exited", no_loader.error.message);
  EXPECT_EQ("ok[] failed[]", Describe(no_loader.report));

  // Withdrawn when the results arrive: loaded, but nothing is installed.
  auto withdrawn =
      PrepareOn(composition, false,
                Hooks(assets.Loader(), asked,
                      {[] { return false; }, [] { return true; }}));
  EXPECT_TRUE(withdrawn.error.IsAbandoned());
  EXPECT_EQ(3u, assets.Uris().size());
  EXPECT_FALSE(ModelOf(*composition)->GetImages().at("image_0")->IsLoaded());
  EXPECT_EQ(0, composition->MemoryUsage());

  // Disposed while the host is asked: nothing is downloaded.
  PreloadHooks disposing{[composition, loader = assets.Loader()](
                             PreloadHooks::LoaderCallback callback) {
                           composition->Dispose();
                           callback(loader, {});
                         },
                         AllowAll()};
  auto disposed = PrepareOn(composition, false, std::move(disposing));
  EXPECT_EQ("Destroyed", disposed.error.code);
  EXPECT_EQ(3u, assets.Uris().size());
}

TEST_F(PreloadTest, BindingHandsThePreparedModelToThePlayer) {
  auto owner = MakeOwner();
  TestPlayer test(owner);
  auto composition = MakeComposition(Parse(kTemplate));
  Assets assets;
  EXPECT_EQ((std::vector<std::string>{"prepared:ok[image/image_0,font/Font-A] "
                                      "failed[video/video_0:load:LoadFailed]",
                                      "result:true:"}),
            BindOn(composition, test.player, owner, Hooks(assets.Loader()), 1));
  EXPECT_EQ(PreloadState::kConsumed, composition->State());
  EXPECT_EQ(nullptr, ModelOf(*composition));
  EXPECT_EQ(0, composition->MemoryUsage());
  EXPECT_TRUE(test.player->IsCurrentInstallation(1));

  // A consumed composition cannot be bound again.
  EXPECT_EQ((std::vector<std::string>{"result:false:Consumed"}),
            BindOn(composition, test.player, owner, Hooks(assets.Loader()), 2));
}

TEST_F(PreloadTest, BindingIsValidatedBeforeAnythingIsPrepared) {
  auto owner = MakeOwner();
  TestPlayer test(owner);
  Assets assets;
  auto asked = std::make_shared<std::atomic<int>>(0);
  auto scaled = MakeComposition(Parse(kTemplate), nullptr, false, 2.f);
  EXPECT_EQ(
      (std::vector<std::string>{"result:false:ScaleMismatch"}),
      BindOn(scaled, test.player, owner, Hooks(assets.Loader(), asked), 1));
  EXPECT_EQ((std::vector<std::string>{"result:false:HostMismatch"}),
            BindOn(MakeComposition(Parse(kTemplate)), test.player, MakeOwner(),
                   Hooks(assets.Loader(), asked), 2));
  auto disposed = MakeComposition(Parse(kTemplate));
  disposed->Dispose();
  EXPECT_EQ(
      (std::vector<std::string>{"result:false:Destroyed"}),
      BindOn(disposed, test.player, owner, Hooks(assets.Loader(), asked), 3));
  EXPECT_EQ(0, asked->load());
  EXPECT_EQ(PreloadState::kAvailable, scaled->State());
}

// The AlphaPlayer composition is built from its main video.
TEST_F(PreloadTest, AlphaPlayerBindingFailsWithoutItsMainVideo) {
  auto config = std::make_shared<AlphaPlayerConfig>(
      AlphaPlayerConfig{.video_path = "https://example.com/v.mp4"});
  auto composition = MakeComposition(nullptr, config);
  Assets assets;
  // Preparation alone succeeds and lists the failure.
  auto prepared = PrepareOn(composition, false, Hooks(assets.Loader()));
  EXPECT_TRUE(prepared.error.IsSuccess());
  EXPECT_EQ("ok[] failed[video/0:load:LoadFailed]", Describe(prepared.report));

  auto owner = MakeOwner();
  TestPlayer test(owner);
  std::string message;
  EXPECT_EQ(
      (std::vector<std::string>{"prepared:ok[] failed[video/0:load:LoadFailed]",
                                "result:false:PreparationFailed"}),
      BindOn(composition, test.player, owner, Hooks(assets.Loader()), 1,
             &message));
  EXPECT_EQ(
      "AlphaPlayer requires a prepared main video to construct its "
      "composition",
      message);
  EXPECT_EQ(PreloadState::kAvailable, composition->State());
}

TEST_F(PreloadTest, BindingFailsOnceWhenTheCompositionIsReleasedWhileLoading) {
  auto owner = MakeOwner();
  TestPlayer test(owner);
  auto composition = MakeComposition(Parse(kTemplate));
  std::weak_ptr<PreloadedComposition> weak = composition;
  // The host answers only after the last reference is gone.
  auto asked = std::make_shared<std::promise<PreloadHooks::LoaderCallback>>();
  PreloadHooks hooks{[asked](PreloadHooks::LoaderCallback callback) {
                       asked->set_value(std::move(callback));
                     },
                     AllowAll()};
  auto results = std::make_shared<std::atomic<int>>(0);
  auto code = std::make_shared<std::string>();
  auto done = GTestExpectation::Make();
  auto request = test.player->BeginCompositionBinding(
      test.player->GetInstanceToken(), 1,
      [results, code, done](bool success, std::string error, std::string) {
        EXPECT_FALSE(success);
        if (++*results > 1) return;
        *code = std::move(error);
        done->Fulfill();
      });
  GetAnimaXResourceThread()->PostTask(
      [composition = std::move(composition), player = test.player, owner,
       hooks = std::move(hooks), request]() mutable {
        composition->Bind(player, request, owner, std::move(hooks),
                          [](PreloadAssetReport) {
                            ADD_FAILURE() << "A released composition prepared";
                          });
        composition.reset();
      });
  auto answer = asked->get_future();
  ASSERT_EQ(std::future_status::ready,
            answer.wait_for(std::chrono::seconds(1)));
  Assets assets;
  answer.get()(assets.Loader(), {});
  EXPECT_FALSE(done->Wait()) << "Binding did not complete";
  EXPECT_TRUE(weak.expired());
  EXPECT_EQ("Destroyed", *code);
  EXPECT_TRUE(assets.Uris().empty());
  auto drained = GTestExpectation::Make();
  GetAnimaXResourceThread()->PostTask([drained] { drained->Fulfill(); });
  EXPECT_FALSE(drained->Wait());
  EXPECT_EQ(1, results->load());
}

// Using the composition after `prepared` released it is caught only under ASan
// or Guard Malloc; a plain build can pass even when it happens.
TEST_F(PreloadTest, PreparedCanReleaseTheLastReference) {
  auto owner = MakeOwner();
  TestPlayer test(owner);
  // Nothing can be loaded, so the binding is prepared inside Bind.
  auto holder = std::make_shared<std::shared_ptr<PreloadedComposition>>(
      MakeComposition(Parse(kPolyfillTemplate)));
  std::weak_ptr<PreloadedComposition> weak = *holder;
  Assets assets;
  auto asked = std::make_shared<std::atomic<int>>(0);
  auto results = std::make_shared<std::atomic<int>>(0);
  auto code = std::make_shared<std::string>();
  auto done = GTestExpectation::Make();
  auto request = test.player->BeginCompositionBinding(
      test.player->GetInstanceToken(), 1,
      [results, code, done](bool, std::string error, std::string) {
        if (++*results > 1) return;
        *code = std::move(error);
        done->Fulfill();
      });
  GetAnimaXResourceThread()->PostTask([holder, player = test.player, owner,
                                       hooks = Hooks(assets.Loader(), asked),
                                       request]() mutable {
    (*holder)->Bind(player, request, owner, std::move(hooks),
                    [holder](PreloadAssetReport) { holder->reset(); });
  });
  EXPECT_FALSE(done->Wait()) << "Binding did not complete";
  auto drained = GTestExpectation::Make();
  GetAnimaXResourceThread()->PostTask([drained] { drained->Fulfill(); });
  EXPECT_FALSE(drained->Wait());
  EXPECT_EQ(0, asked->load());
  EXPECT_TRUE(weak.expired());
  // The model is handed over unless the release wins the race.
  EXPECT_TRUE(code->empty() || *code == "Destroyed") << *code;
  EXPECT_EQ(1, results->load());
}

}  // namespace animax
}  // namespace lynx
