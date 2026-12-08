#ifndef CRUX_LSP_H
#define CRUX_LSP_H

// Lance le serveur Language Server Protocol (LSP) de Crux sur stdin/stdout.
// Gère diagnostics temps réel, autocomplétion contextuelle et hover.
int lsp_run_server(void);

#endif // CRUX_LSP_H
