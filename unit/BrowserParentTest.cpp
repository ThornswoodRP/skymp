// Thornswood #9718. Parent groups belong to a physical record in one file.
#include "libespm/Browser.h"
#include "libespm/GroupUtils.h"
#include <catch2/catch_all.hpp>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace browser_parent_test {

std::string Word(uint32_t value, size_t size = 4)
{
  return std::string(reinterpret_cast<const char*>(&value), size);
}

std::string Field(const char* type, const std::string& bytes)
{
  return type + Word(static_cast<uint32_t>(bytes.size()), 2) + bytes;
}

std::string Record(const char* type, uint32_t id,
                   const std::string& fields = {})
{
  return type + Word(static_cast<uint32_t>(fields.size())) + Word(0) +
    Word(id) + Word(0) + Word(44) + fields;
}

std::string Group(const std::string& label, const std::string& children,
                  espm::GroupType type = espm::GroupType::TOP)
{
  return "GRUP" + Word(static_cast<uint32_t>(24 + children.size())) + label +
    Word(static_cast<uint32_t>(type)) + Word(0) + Word(0) + children;
}

TEST_CASE("Parent lookup follows the exact record across nested groups",
          "[BrowserParent]")
{
  // A matching ID does not make a field payload a child record.
  const auto embedded = Record("KYWD", 0x810);
  const auto fields =
    Field("EDID", std::string("one\0", 4)) + Field("DATA", embedded);
  const auto location = Field("EDID", std::string("ref\0", 4)) +
    Field("DATA", std::string(24, '\0'));
  const auto nested =
    Group(Word(0x802),
          Record("REFR", 0x810, location) + Record("REFR", 0x811, location),
          espm::GroupType::CELL_CHILDREN);
  const auto bytes = Record("TES4", 0) +
    Group("CELL",
          Record("CELL", 0x801, fields) + Record("CELL", 0x802) + nested +
            Record("CELL", 0x803)) +
    Record("KYWD", 0x820) + Group("CELL", Record("CELL", 0x801)) +
    Record("KYWD", 0x821);
  const espm::Browser br(bytes.data(), bytes.size());

  const auto& cells = br.GetRecordsByType("CELL");
  REQUIRE(cells.size() == 4);
  REQUIRE(cells[0]->GetId() == 0x801);
  REQUIRE(br.LookupById(0x801) == cells[3]);
  const auto& root = br.GetParentGroupsEnsured(cells[0]);
  REQUIRE(root.size() == 1);
  REQUIRE(root.front());
  REQUIRE(br.GetParentGroupsEnsured(cells[1]) == root);
  REQUIRE(br.GetParentGroupsEnsured(cells[2]) == root);
  const auto& other = br.GetParentGroupsEnsured(cells[3]);
  REQUIRE(other.size() == 1);
  REQUIRE(other.front() != root.front());

  // Located references need their parents even while the file is being read.
  const auto& refs = br.GetRecordsByType("REFR");
  REQUIRE(refs.size() == 2);
  REQUIRE(br.GetRecordsAtPos(0x802, 0, 0) == refs);
  const auto& parents = br.GetParentGroupsEnsured(refs[0]);
  REQUIRE(parents.size() == 2);
  REQUIRE(parents.front() == root.front());
  REQUIRE(parents.back());
  REQUIRE(parents.back()->GetGroupType() == espm::GroupType::CELL_CHILDREN);
  REQUIRE(br.GetParentGroupsEnsured(refs[1]) == parents);
  const auto& subs = br.GetSubsEnsured(root.front());
  REQUIRE(subs.size() == 4);
  REQUIRE(subs[2]);
  const void* nestedHeader = static_cast<const char*>(subs[2]) + 8;
  REQUIRE(nestedHeader == static_cast<const void*>(parents.back()));
  std::vector<const espm::RecordHeader*> direct;
  espm::ForEachChildRecord(br, root.front(), [&](const auto* rec) {
    direct.push_back(rec);
    return false;
  });
  REQUIRE(direct == decltype(direct){ cells[0], cells[1], cells[2] });

  for (auto id : { 0, 0x820, 0x821 }) {
    const auto* loose = br.LookupById(id);
    REQUIRE(loose);
    REQUIRE_FALSE(br.GetParentGroupsOptional(loose));
    REQUIRE_THROWS_AS(br.GetParentGroupsEnsured(loose), std::runtime_error);
  }
  REQUIRE_FALSE(br.GetParentGroupsOptional(nullptr));
  const espm::Browser empty(nullptr, 0);
  REQUIRE_FALSE(empty.GetParentGroupsOptional(cells[0]));
  REQUIRE_FALSE(br.GetParentGroupsOptional(
    reinterpret_cast<const espm::RecordHeader*>(bytes.data())));
  REQUIRE_FALSE(
    br.GetParentGroupsOptional(reinterpret_cast<const espm::RecordHeader*>(
      bytes.data() + bytes.size() - 1)));
  const auto copy = bytes;
  const espm::Browser second(copy.data(), copy.size());
  const auto* foreign = second.LookupById(0x810);
  REQUIRE(foreign);
  REQUIRE_FALSE(br.GetParentGroupsOptional(foreign));

  // A valid record in a field is inside the group's range but isn't a child.
  const auto offset = bytes.find(embedded);
  REQUIRE(offset != std::string::npos);
  const espm::Browser inner(bytes.data() + offset, embedded.size());
  const auto* payload = inner.LookupById(0x810);
  REQUIRE(payload);
  REQUIRE_FALSE(br.GetParentGroupsOptional(payload));
}

}
