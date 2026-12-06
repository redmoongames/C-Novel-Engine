#pragma once

#include <RmlUi/Core/Decorator.h>

namespace cn {

class ImageDecoratorInstancer final : public Rml::DecoratorInstancer {
public:
    ImageDecoratorInstancer();
    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String& name,
        const Rml::PropertyDictionary& properties, const Rml::DecoratorInstancerInterface& textures) override;

private:
    Rml::PropertyId source_, mode_, sampling_, region_, slices_;
};

inline constexpr std::string_view nearestImageSuffix="?cnovel-nearest";

}
