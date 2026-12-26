#include "functions.h"

/* Functions that spreadsheets use and that have no implementation here yet. They
 * give #UNSUPPORTED! and the formula keeps its text. */
#define KNOWN(name) {name, "", NULL, NULL, false}

const FormulaFunction formula_known_functions[] = {KNOWN("ADTEST"),
                                                   KNOWN("ATL_LAST"),
                                                   KNOWN("CRONBACH"),
                                                   KNOWN("CVMTEST"),
                                                   KNOWN("DDE"),
                                                   KNOWN("FOURIER"),
                                                   KNOWN("GETPIVOTDATA"),
                                                   KNOWN("HPFILTER"),
                                                   KNOWN("INTERPOLATION"),
                                                   KNOWN("LKSTEST"),
                                                   KNOWN("LOGFIT"),
                                                   KNOWN("LOGREG"),
                                                   KNOWN("MULTIPLE.OPERATIONS"),
                                                   KNOWN("PERIODOGRAM"),
                                                   KNOWN("PROB"),
                                                   KNOWN("SFTEST"),
                                                   KNOWN("SSMEDIAN"),
                                                   {NULL, NULL, NULL, NULL, false}};
