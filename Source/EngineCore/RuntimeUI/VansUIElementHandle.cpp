#include "Public/VansUIElementHandle.h"

#include <NsCore/Boxing.h>

#include <NsGui/BaseButton.h>
#include <NsGui/Canvas.h>
#include <NsGui/ContentControl.h>
#include <NsGui/FrameworkElement.h>
#include <NsGui/RoutedEvent.h>
#include <NsGui/RotateTransform.h>
#include <NsGui/TextBlock.h>
#include <NsGui/TranslateTransform.h>
#include <NsGui/UIElement.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

namespace VansRuntime
{
    namespace
    {
        Noesis::UIElement* GetElement(void* native)
        {
            return static_cast<Noesis::UIElement*>(native);
        }

        std::string Lowercase(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return value;
        }

        bool ParseFloat(const std::string& value, float& result)
        {
            char* parseEnd = nullptr;
            const double parsed = std::strtod(value.c_str(), &parseEnd);
            if (parseEnd == value.c_str() || !std::isfinite(parsed) ||
                std::abs(parsed) > std::numeric_limits<float>::max())
                return false;
            while (*parseEnd && std::isspace(static_cast<unsigned char>(*parseEnd))) ++parseEnd;
            if (parseEnd != value.data() + value.size()) return false;
            result = static_cast<float>(parsed);
            return true;
        }
    }

    bool VansUIElementHandle::IsValid() const
    {
        return m_NativeElement != nullptr;
    }

    void VansUIElementHandle::SetText(const std::string& text)
    {
        if (!IsValid())
            return;

        auto* element = GetElement(m_NativeElement);
        if (auto* textBlock = Noesis::DynamicCast<Noesis::TextBlock*>(element))
        {
            textBlock->SetText(text.c_str());
            return;
        }

        if (auto* contentControl = Noesis::DynamicCast<Noesis::ContentControl*>(element))
            contentControl->SetContent(Noesis::Boxing::Box<Noesis::String>(text.c_str()).GetPtr());
    }

    std::string VansUIElementHandle::GetText() const
    {
        if (!IsValid())
            return {};

        auto* element = GetElement(m_NativeElement);
        if (auto* textBlock = Noesis::DynamicCast<Noesis::TextBlock*>(element))
        {
            const char* text = textBlock->GetText();
            return text ? text : "";
        }

        if (auto* control = Noesis::DynamicCast<Noesis::ContentControl*>(element))
            if (Noesis::Boxing::CanUnbox<Noesis::String>(control->GetContent()))
                return Noesis::Boxing::Unbox<Noesis::String>(control->GetContent()).Str();

        return {};
    }

    void VansUIElementHandle::SetVisible(bool visible)
    {
        if (!IsValid())
            return;

        GetElement(m_NativeElement)->SetVisibility(
            visible ? Noesis::Visibility_Visible : Noesis::Visibility_Collapsed);
    }

    bool VansUIElementHandle::IsVisible() const
    {
        if (!IsValid())
            return false;

        return GetElement(m_NativeElement)->GetVisibility() == Noesis::Visibility_Visible;
    }

    void VansUIElementHandle::BindClick(std::function<void()> callback)
    {
        if (!IsValid())
            return;

        auto* element = GetElement(m_NativeElement);
        if (auto* button = Noesis::DynamicCast<Noesis::BaseButton*>(element))
        {
            auto sharedCallback = std::make_shared<std::function<void()>>(std::move(callback));
            button->Click() += [sharedCallback](
                Noesis::BaseComponent* /*sender*/,
                const Noesis::RoutedEventArgs& /*args*/)
            {
                if (*sharedCallback)
                    (*sharedCallback)();
            };
        }
    }

    bool VansUIElementHandle::SetProperty(const std::string& property,
                                          const std::string& value)
    {
        if (!IsValid())
            return false;

        const std::string name = Lowercase(property);
        auto* element = GetElement(m_NativeElement);
        if (name == "text" || name == "content")
        {
            if (!Noesis::DynamicCast<Noesis::TextBlock*>(element) &&
                !Noesis::DynamicCast<Noesis::ContentControl*>(element)) return false;
            SetText(value);
            return true;
        }

        if (name == "visible" || name == "visibility")
        {
            const std::string normalizedValue = Lowercase(value);
            const bool hidden = normalizedValue == "false" || normalizedValue == "0" ||
                normalizedValue == "hidden" || normalizedValue == "collapsed";
            if (!hidden && normalizedValue != "true" && normalizedValue != "1" && normalizedValue != "visible")
                return false;
            element->SetVisibility(normalizedValue == "hidden" ? Noesis::Visibility_Hidden :
                hidden ? Noesis::Visibility_Collapsed : Noesis::Visibility_Visible);
            return true;
        }

        if (name == "opacity")
        {
			float parsed = 0.0f;
			if (!ParseFloat(value, parsed)) return false;
			element->SetOpacity(std::clamp(parsed, 0.0f, 1.0f));
			return true;
        }

        if (Lowercase(value) == "auto")
        {
            const float automatic = std::numeric_limits<float>::quiet_NaN();
            if (name == "canvas.left" || name == "left")
            {
                Noesis::Canvas::SetLeft(element, automatic);
                return true;
            }
            if (name == "canvas.top" || name == "top")
            {
                Noesis::Canvas::SetTop(element, automatic);
                return true;
            }
            if (name == "width" || name == "height")
            {
                auto* target = Noesis::DynamicCast<Noesis::FrameworkElement*>(element);
                if (!target) return false;
                if (name == "width") target->SetWidth(automatic); else target->SetHeight(automatic);
                return true;
            }
            return false;
        }

		float parsed = 0.0f;
		if (!ParseFloat(value, parsed))
			return false;

		if (name == "rotation" || name == "rotate.angle")
		{
			auto* rotation = Noesis::DynamicCast<Noesis::RotateTransform*>(element->GetRenderTransform());
			if (!rotation)
			{
				rotation = new Noesis::RotateTransform();
				element->SetRenderTransform(rotation);
			}
			rotation->SetAngle(parsed);
			return true;
		}
		if (name == "canvas.left" || name == "left")
		{
			Noesis::Canvas::SetLeft(element, parsed);
			return true;
		}
		if (name == "canvas.top" || name == "top")
		{
			Noesis::Canvas::SetTop(element, parsed);
			return true;
		}
		if (name == "width" || name == "height")
		{
			if (parsed < 0) return false;
			if (auto* frameworkElement = Noesis::DynamicCast<Noesis::FrameworkElement*>(element))
			{
				if (name == "width") frameworkElement->SetWidth(parsed);
				else frameworkElement->SetHeight(parsed);
				return true;
			}
			return false;
		}
		if (name == "translatex" || name == "translate.x" ||
			name == "translatey" || name == "translate.y")
		{
			auto* translation = Noesis::DynamicCast<Noesis::TranslateTransform*>(element->GetRenderTransform());
			if (!translation)
			{
				translation = new Noesis::TranslateTransform();
				element->SetRenderTransform(translation);
			}
			if (name == "translatex" || name == "translate.x") translation->SetX(parsed);
			else translation->SetY(parsed);
			return true;
		}
        return false;
    }

	bool VansUIElementHandle::TryGetProperty(const std::string& property, std::string& value) const
	{
		value.clear();
		if (!IsValid())
			return false;

		const std::string name = Lowercase(property);
		if (name == "text" || name == "content")
		{
			auto* native = GetElement(m_NativeElement);
			if (!Noesis::DynamicCast<Noesis::TextBlock*>(native))
			{
				auto* control = Noesis::DynamicCast<Noesis::ContentControl*>(native);
				if (!control || (control->GetContent() && !Noesis::Boxing::CanUnbox<Noesis::String>(control->GetContent())))
					return false;
			}
			value = GetText();
			return true;
		}

		auto* element = GetElement(m_NativeElement);
		if (name == "visible" || name == "visibility")
		{
			const auto visibility = element->GetVisibility();
			value = visibility == Noesis::Visibility_Hidden ? "hidden" :
				visibility == Noesis::Visibility_Collapsed ? "collapsed" : "visible";
			return true;
		}
		if (name == "opacity")
		{
			value = std::to_string(element->GetOpacity());
			return true;
		}
		if (name == "rotation" || name == "rotate.angle")
		{
			auto* rotation = Noesis::DynamicCast<Noesis::RotateTransform*>(element->GetRenderTransform());
			value = std::to_string(rotation ? rotation->GetAngle() : 0.0f);
			return true;
		}
		if (name == "canvas.left" || name == "left")
		{
			const float offset = Noesis::Canvas::GetLeft(element);
			value = std::isnan(offset) ? "auto" : std::to_string(offset);
			return true;
		}
		if (name == "canvas.top" || name == "top")
		{
			const float offset = Noesis::Canvas::GetTop(element);
			value = std::isnan(offset) ? "auto" : std::to_string(offset);
			return true;
		}
		if (name == "width" || name == "height")
		{
			if (auto* frameworkElement = Noesis::DynamicCast<Noesis::FrameworkElement*>(element))
			{
				const float extent = name == "width" ? frameworkElement->GetWidth() : frameworkElement->GetHeight();
				value = std::isnan(extent) ? "auto" : std::to_string(extent);
				return true;
			}
			return false;
		}
		if (name == "translatex" || name == "translate.x" ||
			name == "translatey" || name == "translate.y")
		{
			auto* translation = Noesis::DynamicCast<Noesis::TranslateTransform*>(element->GetRenderTransform());
			const float coordinate = translation
				? ((name == "translatex" || name == "translate.x") ? translation->GetX() : translation->GetY())
				: 0.0f;
			value = std::to_string(coordinate);
			return true;
		}
		return false;
	}
}
