// Every Cubase internal that cubase-mcp depends on: vtable slots, static addresses, field offsets.
// Worked out for Cubase Pro 16.0.5.174, macOS arm64 (docs/internals.md). Nothing else in the code may hard-code
// such a number. Each group names its stability tier (docs/robustness.md, section 1); compat.cpp lists which
// features depend on which group and gates them on builds that are not verified.
#pragma once

#include <cstddef>
#include <cstdint>

#include "abi_resolver.h"

namespace CubaseAbi {

//------------------------------------------------------------------------
// Tier "interface": slots of Steinberg COM-style interfaces with an IID.
// Steinberg versions these by IID (IProject4 ...), so their layout is expected to survive updates.
//------------------------------------------------------------------------
namespace Slot {
// IProjectInformation
constexpr int ProjectCount = 3, ProjectAt = 4 /* (int index) */, ActiveProject = 5;
// IProject4
constexpr int EditContext = 16, CreateTrack = 17;
// IProjectObject(2)
constexpr int Name = 10, SetName = 11, Children = 28;
constexpr int Start = 20, SetStart = 21, Length = 22, End = 24, SetEnd = 25;
// IProjectIterator
constexpr int Next = 3, First = 5;
// IProjectEdit
constexpr int Commit = 4, Insert = 5, Remove = 6, InsertTime = 11, DeleteTime = 12;
// IMidiEvent
constexpr int Channel = 4, SetChannel = 5, Pitch = 6, SetPitch = 7, Velocity = 8, SetVelocity = 9;
// IMidiPart
constexpr int InitContent = 7;
} // namespace Slot

namespace AutoSlot {
constexpr int Automation = 6;           // ITrack -> IAutomation
constexpr int TrackFor = 4;             // IAutomation: (int kind, int create) -> IAutomationTrack
constexpr int SetRead = 9, IsRead = 10; // IAutomation
constexpr int GetValue = 7, SetValue = 8; // ICurvePoint: normalized double
// tier "class": VSTVolumeValue (float)
constexpr Abi::Method DbToPosition {"VSTVolumeValue::dbToPosition", 120};
constexpr Abi::Method PositionToDb {"VSTVolumeValue::positionToDb", 121};
} // namespace AutoSlot

//------------------------------------------------------------------------
// Mixer channel values. ITrack / IController are interfaces; the Binding::Value slots are
// tier "class": primary vtable of internal classes. Abi::Method: located per object by code fingerprint,
// so a vtable that shifts (a base class gains a virtual method) is followed, not misread.
//------------------------------------------------------------------------
namespace MixSlot {
// ITrack
constexpr int Channel = 7;
// IController
constexpr int Lookup = 4; // (const char* name) -> Binding::Value* (owned by the channel)
// Binding::Value (primary vtable)
constexpr Abi::Method SetValue {"Binding::Value::setValue", 29};
constexpr Abi::Method GetValue {"Binding::Value::getValue", 30};
constexpr Abi::Method GetNormalized {"Binding::Value::getNormalized", 36};
constexpr Abi::Method SetNormalized {"Binding::Value::setNormalized", 37};
// Binding::Value edit protocol, as a UI control drives it
constexpr Abi::Method PerformEdit {"Binding::Value::performEdit", 50};
constexpr Abi::Method BeginEdit {"Binding::Value::beginEdit", 51};
constexpr Abi::Method EndEdit {"Binding::Value::endEdit", 52};
// VSTVolumeValue
constexpr Abi::Method GetGain {"VSTVolumeValue::getGain", 116};
constexpr Abi::Method SetGain {"VSTVolumeValue::setGain", 118};
} // namespace MixSlot

namespace FxSlot {
// IValue2 (subobject of Binding values)
constexpr int GetString = 3, SetInt = 6, FromString = 18;
// UMenuValue (primary vtable; base of VstEffectTypeValue and VSTBusValue)
constexpr Abi::Method PopulateMenu {"UMenuValue::populateMenu", 106};
constexpr Abi::Method UpdateRange {"UMenuValue::updateRange", 111};
// IOptionMenu
constexpr int Menu = 5;
// IMenu / IMenuItem
constexpr int ItemAt = 9, Title = 4;
// UCommandMenuItem (primary): the item's value tag
constexpr Abi::Method Tag {"UCommandMenuItem::tag", 34};
constexpr int MaxInsertSlots = 16;
} // namespace FxSlot

//------------------------------------------------------------------------
// Tier "offset": raw field offsets. No accessor exists in VstParamValue's vtables (checked: its
// IVstParamValue interface has two methods, none returns the title). Read only with plausibility checks.
//------------------------------------------------------------------------
namespace Offset {
constexpr size_t ParamTitle = 0x90; // VstParamValue: Steinberg::String title
constexpr size_t ParamUnits = 0xa8; // VstParamValue: Steinberg::String units
constexpr size_t MacroCommandSize = 0x48; // sizeof (MMacroCommand), for operator new before its ctor
} // namespace Offset

//------------------------------------------------------------------------
// Tier "class" and "address" items are located by their code at run time (abi_resolver.h):
// the slot numbers above are those of the analysed build; non-virtual functions and data are
// looked up by id in source/abi_fingerprints.inc (scripts/gen_abi_fingerprints.py).
//------------------------------------------------------------------------

} // namespace CubaseAbi
