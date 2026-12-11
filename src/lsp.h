#ifndef CRUX_LSP_H
#define CRUX_LSP_H

// Runs the Crux Language Server Protocol (LSP) server over stdin/stdout.
// Handles real-time diagnostics, contextual autocompletion, and hover.
int lsp_run_server(void);

#endif // CRUX_LSP_H
