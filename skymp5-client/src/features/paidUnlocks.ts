// Thornswood #11279 and #11283. Read the owner's copy on every attempt,
// including a purchase made without leaving this cell. Match HasSkillUnlock:
// a missing policy is an older server, an empty policy grants no skills.
export function hasPaidUnlock(skill: string): boolean {
  const paid = (globalThis as any).thornswoodPaidUnlocks;
  if (paid == null) return true;
  const cost = paid[skill];
  return Number.isInteger(cost) && cost > 0;
}
