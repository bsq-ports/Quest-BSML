#include "Bridge.hpp"
#include "Worker.hpp"
#include "BSML.hpp"
#include "BSML/Animations/AnimationController.hpp"
#include "BSML/MainThreadScheduler.hpp"
#include "System/IntPtr.hpp"
#include "System/Threading/CancellationToken.hpp"
#include "System/Threading/CancellationTokenSource.hpp"
#include "System/Threading/Tasks/Task_1.hpp"
#include "System/Uri.hpp"
#include "UnityEngine/FilterMode.hpp"
#include "UnityEngine/TextureFormat.hpp"
#include "UnityEngine/TextureWrapMode.hpp"
#include "beatsaber-hook/shared/byref.hpp"
#include "beatsaber-hook/shared/safeptr.hpp"
#include "logging.hpp"
#include <map>

namespace BSML::Images {
namespace {
    using namespace UnityEngine;
    using Error = Utilities::ImageLoadError;
    using Size = std::tuple<int, int, bool>;
    using Target = safe_ptr<AnimationStateUpdater*, true>;

    // Separate size variants from BSML's original path-only cache.
    std::map<std::string, std::map<Size, safe_ptr<Sprite*, true>>> scaled;
    uint64_t session = 0;

    void reset() {
        ++session;
        scaled.clear();
    }

    Worker& worker() {
        static const bool registered = [] {
            Events::onGameDidRestart += &reset;
            return true;
        }();
        static Worker instance;
        return instance;
    }

    bool current(const Target& target, uint64_t generation) {
        return target && target->image && target->imageLoadGeneration == generation;
    }

    Texture2D* upload(Images::Texture& result) {
        auto format = result.format == Format::ETC1 ? TextureFormat::ETC_RGB4 :
                      result.format == Format::ETC2_RGBA ? TextureFormat::ETC2_RGBA8 : TextureFormat::RGBA32;
        auto texture = Texture2D::New_ctor(result.width, result.height, format, result.mipmaps, false);
        texture->set_wrapMode(TextureWrapMode::Clamp);
        texture->LoadRawTextureData(System::IntPtr(result.bytes.data()), int(result.bytes.size()));
        texture->Apply(false, true);
        if (result.mipmaps) texture->set_filterMode(FilterMode::Trilinear);
        return texture;
    }

    void showSprite(const Target& target, uint64_t generation, Sprite* sprite) {
        target->set_controllerData(nullptr);
        target->enabled = false;
        if (current(target, generation)) target->image->set_sprite(sprite);
    }

    void showAnimation(const Target& target, uint64_t generation, AnimationControllerData* animation) {
        target->enabled = true;
        if (current(target, generation)) target->set_controllerData(animation);
    }

    AnimationControllerData* registerAnimation(AnimationController* controller, StringW key, Texture2D* texture,
                                               const Images::Texture& result) {
        ArrayW<Rect> rects(result.frames.size());
        ArrayW<float> delays(result.frames.size());
        for (size_t i = 0; i < result.frames.size(); ++i) {
            auto& f = result.frames[i];
            rects[i] = Rect(float(f.x) / result.width, float(f.y) / result.height,
                            float(f.width) / result.width, float(f.height) / result.height);
            delays[i] = float(f.delayMs);
        }
        return controller->Register(key, texture, rects, delays);
    }
}

// A file loader for callers that own the sprite lifetime (e.g. SpriteAsyncLoader).
// No UI component, URI conversion or second cache. A null task means "use the original loader".
using SpriteTask = System::Threading::Tasks::Task_1<UnityW<UnityEngine::Sprite>>;
BSML_EXPORT_FUNC SpriteTask* BSML_LoadScaledSpriteFileAsync_v1(
    const char* path, int edge, System::Threading::CancellationTokenSource* source) {
    if (!path || !*path || edge < 1 || edge > 4096) return nullptr;
    try {
        auto ticket = std::make_shared<Worker::Ticket>();
        auto job = std::make_shared<std::future<Images::Texture>>(worker().submitFile(
            path, Options{edge, edge, true, true, true, true}, ticket));
        if (!job->valid()) return nullptr;

        safe_ptr<SpriteTask*> task(SpriteTask::New_ctor());
        safe_ptr<System::Threading::CancellationTokenSource*> cancellation(source);
        const auto started = session;
        MainThreadScheduler::ScheduleUntil(
            [job, ticket, cancellation, started] {
                System::Threading::CancellationToken token(cancellation.unchecked_ptr());
                if (started != session || token.IsCancellationRequested) {
                    worker().cancel(ticket);
                    return true;
                }
                return job->wait_for(std::chrono::seconds(0)) == std::future_status::ready;
            },
            [job, task, cancellation, started] {
                System::Threading::CancellationToken token(cancellation.unchecked_ptr());
                if (token.IsCancellationRequested) {
                    task->TrySetCanceled(token);
                    return;
                }
                if (started != session) {
                    task->TrySetResult(nullptr);
                    return;
                }
                Texture2D* texture = nullptr;
                Sprite* sprite = nullptr;
                try {
                    auto result = job->get();
                    texture = upload(result);
                    sprite = Utilities::LoadSpriteFromTexture(texture);
                } catch (const std::exception& e) {
                    ERROR("Scaled sprite failed: {}", e.what());
                }
                if (!sprite && texture) Object::Destroy(texture);
                if (!task->TrySetResult(sprite) && sprite) {
                    Object::Destroy(sprite);
                    Object::Destroy(texture);
                }
            });
        return task.ptr();
    } catch (const std::exception& e) {
        ERROR("Cannot schedule scaled sprite: {}", e.what());
        return nullptr;
    }
}

bool RemoveScaled(StringW path) {
    auto entry = scaled.extract(std::string(path));
    if (entry.empty()) return false;
    for (auto& [size, sprite] : entry.mapped()) {
        if (!sprite) continue;
        auto texture = sprite->get_texture();
        Object::Destroy(sprite.ptr());
        if (texture) Object::Destroy(texture);
    }
    return true;
}

void SetScaled(AnimationStateUpdater* updater, StringW path, bool loading, Utilities::ScaleOptions options,
               bool cached, std::function<void()> done, std::function<void(Error)> error) {
    const auto started = session;
    Target target(updater);
    auto generation = target->imageLoadGeneration;
    auto name = std::string(path);
    Size size{options.width, options.height, options.maintainRatio};
    auto key = "bsml-scaled/" + std::to_string(options.width) + "/" + std::to_string(options.height)
               + (options.maintainRatio ? "/fit/" : "/stretch/") + name;
    auto controller = AnimationController::get_instance();
    AnimationControllerData* existing = nullptr;
    if (controller->TryGetAnimationControllerData(key, existing)) {
        showAnimation(target, generation, existing);
        if (current(target, generation) && done) done();
        return;
    }
    if (cached) {
        if (auto it = scaled.find(name); it != scaled.end()) {
            auto hit = it->second.find(size);
            if (hit != it->second.end() && hit->second) {
                showSprite(target, generation, hit->second.ptr());
                if (current(target, generation) && done) done();
                return;
            }
        }
    }
    if (loading && controller->loadingAnimation)
        showAnimation(target, generation, controller->loadingAnimation);
    if (!current(target, generation)) return;

    System::Uri* uri = nullptr;
    bool remote = System::Uri::TryCreate(path, System::UriKind::Absolute, by_ref(uri));
    auto fail = [target, generation, error](Error reason) {
        if (!current(target, generation)) return;
        target->set_controllerData(nullptr);
        target->enabled = false;
        if (current(target, generation) && error) error(reason);
    };
    auto start = [=](ArrayW<uint8_t> data) {
        if (session != started || !current(target, generation)) return;
        if (!data || !data.size()) {
            fail(remote ? Error::NetworkError : Error::GetDataError);
            return;
        }
        std::shared_ptr<std::future<Images::Texture>> job;
        try {
            job = std::make_shared<std::future<Images::Texture>>(worker().submit(
                {data.begin(), data.size()}, {options.width, options.height, options.maintainRatio}));
        } catch (const std::exception& e) {
            ERROR("Cannot start image processing: {}", e.what());
        }
        if (!job || !job->valid()) {
            fail(Error::ImageParsingError);
            return;
        }
        MainThreadScheduler::ScheduleUntil(
            [job] { return job->wait_for(std::chrono::seconds(0)) == std::future_status::ready; },
            [=] {
                if (session != started || !current(target, generation)) return;
                Images::Texture result;
                try {
                    result = job->get();
                } catch (const std::exception& e) {
                    ERROR("Native image processing failed: {}", e.what());
                    fail(Error::ImageParsingError);
                    return;
                }
                auto texture = upload(result);
                if (result.frames.size() > 1) {
                    auto animation = registerAnimation(AnimationController::get_instance(), key, texture, result);
                    showAnimation(target, generation, animation);
                } else {
                    auto sprite = Utilities::LoadSpriteFromTexture(texture);
                    if (!sprite) {
                        Object::Destroy(texture);
                        fail(Error::ImageParsingError);
                        return;
                    }
                    if (cached) {
                        auto& entry = scaled[name][size];
                        if (!entry) entry = sprite;
                        else {
                            Object::Destroy(sprite);
                            Object::Destroy(texture);
                            sprite = entry.ptr();
                        }
                    }
                    showSprite(target, generation, sprite);
                }
                if (current(target, generation) && done) done();
            });
    };
    if (remote) Utilities::DownloadData(uri->get_AbsoluteUri(), start);
    else Utilities::GetData(path, start);
}
}
