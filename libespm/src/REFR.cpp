#include "libespm/REFR.h"
#include "libespm/RecordHeaderAccess.h"

namespace espm {

REFR::Data REFR::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  espm::RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "NAME", 4)) {
        result.baseId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "XSCL", 4)) {
        result.scale = *reinterpret_cast<const float*>(data);
      } else if (!std::memcmp(type, "DATA", 4)) {
        result.loc = reinterpret_cast<const LocationalData*>(data);
      } else if (!std::memcmp(type, "XTEL", 4)) {
        result.teleport = reinterpret_cast<const DoorTeleport*>(data);
      } else if (!std::memcmp(type, "XPRM", 4)) {
        result.boundsDiv2 = reinterpret_cast<const float*>(data);
        // THORNSWOOD (Thornswood #9076). Bounds, color, a float, then the
        // shape: 1 box, 2 sphere, 3 plane, 4 line.
        if (dataSize >= 32) {
          result.primitiveType = *reinterpret_cast<const uint32_t*>(data + 28);
        }
      } else if (!std::memcmp(type, "XTRI", 4) && dataSize >= 4) {
        result.collisionLayer = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "XCNT", 4)) {
        result.count = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "XAPD", 4)) {
        result.isParentActivationOnly =
          *reinterpret_cast<const uint8_t*>(data);
      } else if (!std::memcmp(type, "XAPR", 4)) {
        ActivationParentInfo info;
        info = *reinterpret_cast<const ActivationParentInfo*>(data);
        result.activationParents.push_back(info);
      } else if (!std::memcmp(type, "XESP", 4) && dataSize >= 5) {
        result.enableParentId = *reinterpret_cast<const uint32_t*>(data);
        result.enableParentOpposite =
          (*reinterpret_cast<const uint8_t*>(data + 4) & 1) != 0;
      } else if (!std::memcmp(type, "XEZN", 4) && dataSize >= 4) {
        result.encounterZoneId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "XLKR", 4)) {
        [[likely]] if (dataSize == 8) {
          result.linkedRefKeywordId = *reinterpret_cast<const uint32_t*>(data);
          result.linkedRefId = *reinterpret_cast<const uint32_t*>(data + 4);
          result.linkedRefs.emplace_back(result.linkedRefKeywordId,
                                         result.linkedRefId);
        } else if (dataSize == 4) {
          result.linkedRefId = *reinterpret_cast<const uint32_t*>(data);
          result.linkedRefs.emplace_back(0, result.linkedRefId);
        }
      } else if (!std::memcmp(type, "XLCN", 4) && dataSize >= 4) {
        result.persistentLocationId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "XLRT", 4)) {
        result.locationRefTypeIds.assign(
          reinterpret_cast<const uint32_t*>(data),
          reinterpret_cast<const uint32_t*>(data) + dataSize / 4);
      } else if (!std::memcmp(type, "XOWN", 4)) {
        result.ownerFaction = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "FULL", 4)) {
        result.mapMarkerName = *reinterpret_cast<const lstring*>(data);
      } else if (!std::memcmp(type, "FNAM", 4)) {
        result.mapMarkerFlags = *reinterpret_cast<const MapMarkerFlags*>(data);
      } else if (!std::memcmp(type, "XLOC", 4) && dataSize >= 1) {
        result.hasLock = true;
        result.lockLevel = *reinterpret_cast<const uint8_t*>(data);
        if (dataSize >= 8) {
          result.lockKeyId = *reinterpret_cast<const uint32_t*>(data + 4);
        }
      } else if (!std::memcmp(type, "TNAM", 4)) {
        result.mapMarkerType = *reinterpret_cast<const MapMarkerType*>(data);
      }
    },
    compressedFieldsCache);
  return result;
}

}
