// Engine input to RmlUi key identifiers and menu navigation.

#include "Ui/RmlUiHostImpl.h"

#include "Input/Input.h"

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#pragma warning(pop)

using namespace RmlUiDetail;

namespace RmlUiDetail
{

    Rml::Input::KeyIdentifier desiredDirection(const Dark::Input& input)
    {
        if (input.buttonDown(Dark::GamepadButton::DPadLeft))
            return Rml::Input::KI_LEFT;
        if (input.buttonDown(Dark::GamepadButton::DPadRight))
            return Rml::Input::KI_RIGHT;
        if (input.buttonDown(Dark::GamepadButton::DPadUp))
            return Rml::Input::KI_UP;
        if (input.buttonDown(Dark::GamepadButton::DPadDown))
            return Rml::Input::KI_DOWN;

        const float x  = input.axis(Dark::GamepadAxis::LeftX);
        const float y  = input.axis(Dark::GamepadAxis::LeftY);
        const float ax = x < 0.0f ? -x : x;
        const float ay = y < 0.0f ? -y : y;
        if (ax < kStickThreshold && ay < kStickThreshold)
            return Rml::Input::KI_UNKNOWN;
        if (ax >= ay)
            return x > 0.0f ? Rml::Input::KI_RIGHT : Rml::Input::KI_LEFT;
        // XInput Y is up-positive.
        return y > 0.0f ? Rml::Input::KI_UP : Rml::Input::KI_DOWN;
    }

    Rml::Input::KeyIdentifier menuDirection(const Dark::Input& input)
    {
        if (input.keyDown(Dark::Key::Left))
            return Rml::Input::KI_LEFT;
        if (input.keyDown(Dark::Key::Right))
            return Rml::Input::KI_RIGHT;
        if (input.keyDown(Dark::Key::Up) || input.keyDown(Dark::Key::W))
            return Rml::Input::KI_UP;
        if (input.keyDown(Dark::Key::Down) || input.keyDown(Dark::Key::S))
            return Rml::Input::KI_DOWN;
        return desiredDirection(input);
    }

} // namespace RmlUiDetail
