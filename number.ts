import { native } from "ziran";

// Cell number text with fifteen significant digits, like C's %.15g.
export const numberText: (value: number) => string = native("formula.numberText");
