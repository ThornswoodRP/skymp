#pragma once
#include "libespm/LoadOrder.h"
#include <array>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Thornswood #6237: the ids inside a saved change form, kept by the plugin
// that owns them instead of by where that plugin loads.
//
// A form's own keys are kept as descriptors already ("3a4b:Skyrim.esm" for
// formDesc, baseDesc, worldOrCellDesc and the rest), so a load order change
// cannot move the form itself. What the form holds was kept as the raw id
// the game uses this session: the top byte (or, for a light plugin, the 12
// bit index under 0xFE) is the plugin's place in the load order. Add a
// plugin in front of another, or take one out, and every item, spell, head
// part, race and magic effect from the plugins after it pointed at some other
// form, or at none.
//
// Encode rewrites those ids as descriptors, the way the form's keys are
// written, in the document the driver stores. Decode turns them back into the
// ids this load order gives them.
//
// A RAW ID A LOADED PLUGIN OWNS STOPS THE LOAD (Thornswood #7489). Encode
// writes every such id as a descriptor, so in a change form one can only
// come from a world saved before this encoder, and both servers' worlds were
// set aside at the wipe of 29 November 2026. Reading it as a number would
// put whatever form now sits at that place in the load order on the
// character, so Decode throws, naming the form, the field and the plugin,
// and the world is left as it was. The numbers Encode itself keeps still
// read as numbers: 0, ids at or above 0xFF000000, and an id no loaded plugin
// owns.
//
// The fields, all of them that hold a plugin's form id:
//   inv.entries[]          baseId, enchantmentId, poisonId,
//                          made.effects[].effectId,
//                          madeEnchantment.effects[].effectId,
//                          madePoison.effects[].effectId
//   equipmentDump          inv.entries[] (as above), leftSpell, rightSpell,
//                          voiceSpell, instantSpell
//   learnedSpells[]
//   learnedEnchantments[]  (Thornswood #4579)
//   appearanceDump         raceId, headpartIds[], headTextureSetId
//   effects[]              effectId
//   pickupExtra            enchantmentId, poisonId, made, madeEnchantment
//                          and madePoison effects
// dynamicFields belong to the gamemode, which writes what it likes there.
//
// Ids that stay numbers: 0 (none), and ids at or above 0xFF000000, which the
// server or a game session made and no plugin owns. One exception, the made
// ids: a brewed bottle's baseId is Inventory::MadeBaseId of what is in it,
// as is the poisonId of a blade it was put on (madePoison), and a made
// enchantment's enchantmentId is Inventory::MadeEnchantmentId of it, hashes
// over its magic effects' raw ids. A load order change changes those raw ids,
// so the hash has to change with them. Encode writes "made" in place of such
// an id when it is the hash of what the entry carries, and Decode puts back
// the hash of the decoded effects.
//
// A descriptor whose plugin is not loaded stops the load: the world is left
// as it was and the error names the form, the field and the plugin. A
// plugin taken out on purpose is named in forgetPlugins, and then what came
// from it is dropped (an item, a spell, a head part, an effect), each one
// said in the notes the driver logs.
//
// A FORM THAT IS ITSELF A FORGOTTEN PLUGIN'S (Thornswood #9569). The form's
// own keys name plugins too, and the world turns them into ids as it loads
// (WorldState::LoadChangeForm, FormDesc::ToFormId), which throws for a
// plugin that is not loaded, so one such form stopped the whole server
// starting. Decode now answers for the form as a whole:
//   - formDesc, baseDesc or a templateChain entry of a forgotten plugin's:
//     the record the form is a change of is gone, so the form is dropped
//     (Form::Drop), with what it held;
//   - a form that is not a character standing in a forgotten plugin's cell
//     or world: the place is gone, so the form is dropped;
//   - a character (profileId 0 or more) standing in one: put at their spawn
//     point, as if they had respawned;
//   - a spawn point in one: a character's becomes the server's first start
//     point (startPoints in the settings, the place a new character starts),
//     anything else's becomes where it stands.
// Each is said in the notes. A character whose place is gone when the server
// names no start point stops the load, saying so.
class StableIds
{
public:
  // Where a character goes when every place the save gives them is gone.
  struct Place
  {
    std::string cellOrWorld; // a descriptor, "3c:Skyrim.esm"
    std::array<float, 3> pos{};
    float angleZ = 0.f;
  };

  StableIds(espm::LoadOrder loadOrder, std::vector<std::string> forgetPlugins,
            std::optional<Place> startPoint = std::nullopt);

  // What Decode says of a change form as a whole.
  enum class Form
  {
    Keep,
    Drop // it is a forgotten plugin's, or stood in one's place
  };

  // What Encode or Decode did that the log should say.
  using Notes = std::vector<std::string>;

  // In place, on a document MpChangeForm::ToJson wrote.
  void Encode(nlohmann::json& changeForm, Notes& notes) const;

  // In place, before MpChangeForm::JsonToChangeForm reads it. Throws when a
  // descriptor names a plugin that is neither loaded nor forgotten, or names
  // no form. A form it answers Drop for is not to be loaded at all.
  Form Decode(nlohmann::json& changeForm, Notes& notes) const;

  // In place, on an inventory ({"entries": [...]}) kept anywhere else: the
  // gamemode's own saves keep whole pack entries (a merchant's stock, a
  // stall's goods, a cart's load), and ScampServer's encodeInventory and
  // decodeInventory hand them here (Thornswood #6245). The same fields and
  // the same made ids as an inventory inside a change form. Decode drops an
  // entry from a forgotten plugin and throws for one whose plugin is not
  // loaded, as above; `where` names what is being read in both. Unlike a
  // change form, a raw id here is read as the number it is: the gamemode
  // writes its packs with raw ids until Thornswood #7602 is on Main, so the
  // refusal above waits for that here.
  void EncodeInventory(nlohmann::json& inventory, const std::string& where,
                       Notes& notes) const;
  void DecodeInventory(nlohmann::json& inventory, const std::string& where,
                       Notes& notes) const;

  const espm::LoadOrder& GetLoadOrder() const noexcept { return loadOrder; }

  static constexpr const char* kMade = "made";

private:
  // What Decode does with a raw id a loaded plugin owns.
  enum class RawIds
  {
    Refuse, // a change form: throw, as above
    Read    // the gamemode's own packs, until #7602 is on Main
  };

  void EncodeExtra(nlohmann::json& extra, bool hasBaseId,
                   const std::string& where, Notes& notes) const;
  bool DecodeExtra(nlohmann::json& extra, bool hasBaseId,
                   const std::string& where, RawIds raw, Notes& notes) const;
  void DecodeEntries(nlohmann::json& inventory, const std::string& where,
                     RawIds raw, Notes& notes) const;
  nlohmann::json EncodeId(uint32_t id, const std::string& where,
                          Notes& notes) const;
  // Nothing when the id came from a forgotten plugin.
  std::optional<uint32_t> DecodeId(const nlohmann::json& value,
                                   const std::string& where, RawIds raw,
                                   Notes& notes) const;

  // The forgotten plugin a form's own key names, if it names one.
  std::optional<std::string> Forgotten(const nlohmann::json& changeForm,
                                       const char* key) const;
  // The form's own keys: Keep, or Drop with the reason in the notes.
  Form DecodePlace(nlohmann::json& changeForm, const std::string& form,
                   Notes& notes) const;

  const espm::LoadOrder loadOrder;
  const std::set<std::string> forgetPlugins;
  const std::optional<Place> startPoint;
};
