#ifndef CRUX_FMT_H
#define CRUX_FMT_H

// Formate un code source Crux selon les conventions officielles (4 espaces, `else` sur nouvelle ligne).
// L'appelant doit libérer la chaîne retournée avec free().
char *crux_format_source(const char *source);

#endif // CRUX_FMT_H
