#pragma once
#include "Helpers/utilities.hpp"
#include "BSML/Animations/AnimationStateUpdater.hpp"

namespace BSML::Images {
    void SetScaled(AnimationStateUpdater* target, StringW path, bool loading, Utilities::ScaleOptions options,
                   bool cached, std::function<void()> done, std::function<void(Utilities::ImageLoadError)> error);
    bool RemoveScaled(StringW path);
}
