#include "ItemNameStackHook.h"
#include "TextDisplayNames.h"

/*
  THORNSWOOD PATCH (Thornswood #7169). BSExtraData's virtual 0x2 is
  IsNotEqual, which the game asks of each extra when it decides whether an
  item's extra list is the same as one already in the pack. The game's
  ExtraTextDisplayData has none of its own, so any two names compared equal
  and the game folded a named item into another of the same record. This
  puts one in its vtable: the game's answer, or a set name that differs.
*/
namespace {
using Display = RE::ExtraTextDisplayData;

bool IsNotEqual(const Display* self, const RE::BSExtraData* rhs);
decltype(&IsNotEqual) _IsNotEqual = nullptr;

TextDisplayNames::Name NameOf(const Display* d)
{
  TextDisplayNames::Name name;
  name.custom = d->ownerInstance == Display::DisplayDataType::kCustomName;
  name.text = d->displayName.c_str();
  return name;
}

bool IsNotEqual(const Display* self, const RE::BSExtraData* rhs)
{
  if (_IsNotEqual(self, rhs)) {
    return true;
  }
  if (!self || !rhs || rhs->GetType() != RE::ExtraDataType::kTextDisplayData) {
    return false;
  }
  return TextDisplayNames::TellApart(NameOf(self),
                                     NameOf(static_cast<const Display*>(rhs)));
}
}

void ItemNameStackHook::Install()
{
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ExtraTextDisplayData[0] };
  _IsNotEqual =
    reinterpret_cast<decltype(_IsNotEqual)>(vtbl.write_vfunc(0x2, IsNotEqual));
  logger::info("ExtraTextDisplayData hooked so set names keep items apart");
}
