#pragma once

#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Factory.h>

namespace nw::toolset {

// RmlUi does not register the button tag. Its form-control base supplies tab
// focus and disabled behavior; the document already handles Enter/Space clicks.
// Labels remain ordinary RML children. No extra per-button state is retained.
class RmlButton final : public Rml::ElementFormControl {
public:
    explicit RmlButton(const Rml::String& tag_name)
        : Rml::ElementFormControl(tag_name)
    {
    }

    Rml::String GetValue() const override { return GetAttribute<Rml::String>("value", ""); }
    void SetValue(const Rml::String& value) override { SetAttribute("value", value); }
    bool IsSubmitted() override { return false; }
};

// The Rml factory is a process singleton. Register after each Rml::Initialise;
// the instancer must outlive all documents and Rml::Shutdown.
inline void register_rml_buttons()
{
    static Rml::ElementInstancerGeneric<RmlButton> instancer;
    Rml::Factory::RegisterElementInstancer("button", &instancer);
}

} // namespace nw::toolset
