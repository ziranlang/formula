import { native } from "ziran/host";

// Bounded integer expressions without eval or a platform-specific interpreter.
export const evaluate: (
  text: string,
  values: Record<string, number>,
  limit: number
) => { ok: boolean; value: number } = native("formula.evaluate");
