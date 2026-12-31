#pragma once

#include "../ControllerTypes.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace nsdk::ctls::svr
{
    // Provider-neutral, semantic state emitted by the server controller layer.
    // It deliberately contains no physical-device identity or raw HID report.
    struct VirtualControllerState
    {
        float leftX = 0.0f;
        float leftY = 0.0f;
        float rightX = 0.0f;
        float rightY = 0.0f;
        float leftTrigger = 0.0f;
        float rightTrigger = 0.0f;
        // XInput-compatible bit layout (GamepadButton in GameControllerSvr.cpp).
        // It is a semantic bitmask, not evidence of an Xbox source or target.
        uint32_t buttons = 0;
    };

    // A guest-visible virtual-controller target. Platform providers implement
    // this boundary; negotiation selects a semantic profile before a provider
    // instance is created. This keeps a retired provider such as ViGEm from
    // becoming the input protocol's architectural foundation.
    class IVirtualControllerTarget
    {
    public:
        virtual ~IVirtualControllerTarget() = default;

        virtual ControllerTargetProfile GetProfile() const noexcept = 0;
        virtual bool IsReady() const noexcept = 0;
        virtual void ApplyState(const VirtualControllerState& state) noexcept = 0;
        virtual void Neutralize() noexcept = 0;
    };

    class IVirtualControllerTargetFactory
    {
    public:
        virtual ~IVirtualControllerTargetFactory() = default;

        // Declared before any allocation so a provider is never asked to
        // attempt a profile it was not written for. A provider that answers
        // false owns none of the assumptions of the profile it declined.
        virtual bool SupportsProfile(
            ControllerTargetProfile profile) const noexcept = 0;

        // A null result means the provider could not create the requested
        // target. Callers must return an explicit rejection, never inject into
        // a different profile as a fallback.
        virtual std::unique_ptr<IVirtualControllerTarget> Create(
            ControllerTargetProfile profile,
            int8_t slot) = 0;
    };

    // Ordered provider set, looked up by profile. A provider is never asked
    // for a profile it did not declare. Creation tries every provider that
    // supports that profile so native HID can fail closed into ViGEm without
    // substituting a different guest identity.
    class VirtualControllerTargetRegistry final : public IVirtualControllerTargetFactory
    {
    public:
        void RegisterProvider(std::unique_ptr<IVirtualControllerTargetFactory> provider)
        {
            if (provider)
                m_providers.push_back(std::move(provider));
        }

        bool SupportsProfile(ControllerTargetProfile profile) const noexcept override
        {
            return FindProvider(profile) != nullptr;
        }

        std::unique_ptr<IVirtualControllerTarget> Create(
            ControllerTargetProfile profile,
            int8_t slot) override
        {
            if (profile == ControllerTargetProfile::NONE)
                return nullptr;
            for (const auto& provider : m_providers)
            {
                if (!provider->SupportsProfile(profile))
                    continue;
                try
                {
                    auto target = provider->Create(profile, slot);
                    if (target)
                        return target;
                }
                catch (...)
                {
                }
            }
            return nullptr;
        }

    private:
        IVirtualControllerTargetFactory* FindProvider(
            ControllerTargetProfile profile) const noexcept
        {
            if (profile == ControllerTargetProfile::NONE)
                return nullptr;
            for (const auto& provider : m_providers)
            {
                if (provider->SupportsProfile(profile))
                    return provider.get();
            }
            return nullptr;
        }

        std::vector<std::unique_ptr<IVirtualControllerTargetFactory>> m_providers;
    };
} // namespace nsdk::ctls::svr
