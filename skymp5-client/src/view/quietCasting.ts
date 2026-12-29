import * as sp from "skyrimPlatform";

// THORNSWOOD (Thornswood #9823). While quiet, no spell of this form's makes
// its own sounds on this machine (QuietCasters.h in skyrim-platform).
export const setCastsQuietly = (formId: number, quiet: boolean): void => {
  (sp as any).setCastsQuietly(formId, quiet);
};
