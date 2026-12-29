# Changelog

## Unreleased

- Build spreadsheet formulas with FTLC by naming the structures returned across source files.
- Preserve literal tildes in searches, lookups and criteria unless they escape *, ? or ~.
- Handle empty text and instance limits in TEXTBEFORE and TEXTAFTER. Keep TEXTSPLIT padding errors in padded cells.
- Honor binary searches and reject invalid modes in XLOOKUP and XMATCH. XLOOKUP can find blanks and evaluates its fallback only on a miss.
- Read the latest ATL_LAST value only from an explicitly supplied host feed.
- Keep sums, averages and text joins meaningful when rows or columns are deleted.
- Resolve GETPIVOTDATA through workbook pivot metadata and reject ordinary ranges.
- Recalculate what-if tables over sparse ranges and shared array formulas.
- Calculate Fourier transforms, periodograms, interpolation and Hodrick–Prescott trends.
- Fit logarithmic regressions and shifted logarithmic curves.
- Calculate normality tests, Cronbach’s alpha, grouped medians and discrete probabilities.
- Solve linear systems, decompose matrices and evaluate additional probability densities.
- Size telephone circuits and estimate blocking and offered traffic.
- Calculate error integrals, gamma variants, Lambert W and engineering comparisons.
- Calculate Bessel and complex gamma functions, option prices and random samples.
- Calculate integer sequences, divisor functions, prime counts and floating-point properties.
- Calculate bond prices, yields, coupon schedules, treasury bills and depreciation.
- Evaluate R probability functions and additional continuous and discrete distributions.
- Calculate Gregorian Easter holidays and Hebrew calendar dates.
- Calculate complex arithmetic and trigonometric functions with i or j.
- Filter records by criteria for database counts, lookups and summaries.
- Calculate matrix products, inverses, determinants and fitted linear and exponential models.
- Calculate normal, t, chi-square, F, binomial and Poisson probabilities and statistical tests.
- Convert measurement units and number bases and calculate bitwise operations.
- Calculate correlation, covariance, linear forecasts, regression errors and frequency tables.
- Calculate loan payments, interest, rates, asset depreciation and cash-flow returns.
- Calculate NORM.DIST and T.TEST, including their legacy names and all three sample types.
- Test, extract and replace text with REGEXTEST, REGEXEXTRACT and REGEXREPLACE.

- Calculate LET, FILTER and AGGREGATE, including Excel compatibility prefixes.

- Update arithmetic, text and aggregate formulas when rows or columns are deleted.

- Calculate formulas with 281 functions through `formula/calculate`, in C99 after OpenFormula.
- Read more typed dates and times and keep the way they were written as the number format.
- Keep the text of formulas from files that cannot be read, with the value `#UNSUPPORTED!`.
- Show `#UNSUPPORTED!` in every formula that depends on a function that is not ready, also inside `IFERROR`.
- Go only to filled cells in `COUNTIF`, `SUMIF` and the like when empty cells can't meet the condition.
- Hold at most 512 MiB in one calculation. Limit joined text to 1,048,576 bytes, refuse numbers that are too large for `ADDRESS`, `MATCH` and `SUBTOTAL`, and round `HYPOT` once.
- Restore the TypeScript types of `formula/reference`.
- Decode UTF-8 input before reading reference offsets or quoting sheet names.

- Add `shiftReferences` for row and column edits and `rewriteSheet` for renamed
  or removed sheets. Share C99 interval and decimal-pattern operations with
  document providers. Keep the existing TypeScript reference imports.

- Declare BSD-3-Clause in the package manifest and include the license in the package.

- Compile formula evaluation, cell references, and numeric formatting directly into portable ZX.
