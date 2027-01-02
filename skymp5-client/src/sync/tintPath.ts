// A tint names a DDS relative to the texture directory. The shipped
// Riekling masks include an apostrophe in their first directory (#11309).
export function isTintPath(value: unknown): value is string {
  return typeof value === "string" && value.length <= 200 &&
    !value.includes("..") && !/^[\\/]/.test(value) &&
    /^[a-z0-9_ .\\/'()-]+\.dds$/i.test(value);
}
