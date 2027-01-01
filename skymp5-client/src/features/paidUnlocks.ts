import { storage } from "skyrimPlatform";

// Thornswood #11279 and #11283. Read the live owner model on each press.
// An empty object means no skills. Until the snapshot arrives there is
// nothing to grant and no missing skill to report.
export function hasPaidUnlock(skill: "locks" | "ride"): boolean | undefined {
  if (storage["ownerModelSet"] !== true) return undefined;
  const owner = storage["ownerModel"] as {
    thornswoodCharacter?: { unlocks?: Record<string, number>; mountPolicy?: number };
  } | undefined;
  const policy = owner?.thornswoodCharacter;
  const paid = policy?.unlocks;
  if (!paid || typeof paid !== "object" || Array.isArray(paid) ||
      (skill === "ride" && policy?.mountPolicy !== 1)) return undefined;
  const cost = paid[skill];
  return Number.isInteger(cost) && cost > 0;
}
