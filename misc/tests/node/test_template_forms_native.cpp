// Thornswood #9799. Built and run by test_template_forms_native.js against
// the real TemplateFormsFor.h.
//
// A stand-in for TESActorBaseData::CopyFromTemplateForms reads one actor
// base per template use flag. Handed TemplateFormsFor::Make, every flag
// reads the NPC's template. Handed the address of an array's header (what
// evaluateLeveledNpc passed until 22 Dec 2026), the entries are the header's
// fields, none of them the template.
#include "TemplateFormsFor.h"

#include <cstdint>
#include <cstdio>
#include <vector>

struct ActorBase
{
  int id;
};

// The header of RE::BSTArray: data, capacity (and padding), size. Three
// pointers wide.
struct ArrayHeader
{
  ActorBase** data;
  std::uint32_t capacity;
  std::uint32_t pad;
  std::uint32_t size;
  std::uint32_t pad2;
};
static_assert(sizeof(ArrayHeader) == 3 * sizeof(void*),
              "the header is read as three entries");

static int pass = 0, fail = 0;
static void Yes(const char* what, bool cond)
{
  std::printf("%s  %s\n", cond ? "PASS" : "FAIL", what);
  (cond ? pass : fail)++;
}

// What is taken from the array for the flags copied.
static std::vector<ActorBase*> Read(ActorBase** forms, std::uint16_t flags)
{
  std::vector<ActorBase*> out;
  for (std::size_t bit = 0; bit < TemplateFormsFor::kFlagCount; ++bit) {
    if (flags & (1u << bit)) {
      out.push_back(forms[bit]);
    }
  }
  return out;
}

int main()
{
  ActorBase tmpl{ 7 };
  const std::uint16_t everyFlag = 0x1fff; // kTraits .. kKeywords

  Yes("the array covers kTraits to kKeywords, 13 flags",
      TemplateFormsFor::kFlagCount == 13);

  auto forms = TemplateFormsFor::Make(&tmpl);
  auto read = Read(forms.data(), everyFlag);
  bool allTemplate = read.size() == 13;
  for (auto* base : read) {
    allTemplate = allTemplate && base == &tmpl;
  }
  Yes("every flag copied reads the NPC's own template", allTemplate);

  const std::uint16_t traitsAndInventory = (1u << 0) | (1u << 8);
  auto some = Read(forms.data(), traitsAndInventory);
  Yes("a template using only some flags reads the template for each of them",
      some.size() == 2 && some[0] == &tmpl && some[1] == &tmpl);

  // The cause: a BSTArray's address read as the array. Only the header's
  // own three entries are read here.
  ActorBase* chain[1] = { &tmpl };
  ArrayHeader header{ chain, 1, 0, 1, 0 };
  const std::uint16_t traitsStatsFactions = 0x7;
  auto wrong = Read(reinterpret_cast<ActorBase**>(&header), traitsStatsFactions);
  bool anyTemplate = false;
  for (auto* base : wrong) {
    anyTemplate = anyTemplate || base == &tmpl;
  }
  Yes("an array's header read as the array gives no entry the template (the crash)",
      wrong.size() == 3 && !anyTemplate &&
        reinterpret_cast<void*>(wrong[0]) == reinterpret_cast<void*>(chain));

  std::printf("%d passed, %d failed\n", pass, fail);
  return fail == 0 ? 0 : 1;
}
