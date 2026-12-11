#define _XOPEN_SOURCE 700

#include "lsp.h"
#include "diag.h"
#include "arena.h"
#include "ast.h"
#include "fmt.h"
#include "parser.h"
#include "sema.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// =========================================================================
// Dynamic buffer for building JSON responses cleanly
// =========================================================================

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

// Appends `n` bytes to a StrBuf.
static void sb_append_n(StrBuf *sb, const char *s, size_t n) {
    if (sb->len + n + 1 > sb->cap) {
        size_t ncap = (sb->cap == 0) ? 256 : sb->cap * 2;
        while (ncap < sb->len + n + 1) ncap *= 2;
        sb->data = (char *)realloc(sb->data, ncap);
        sb->cap = ncap;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

// Appends a NUL-terminated C string to a StrBuf.
static void sb_append(StrBuf *sb, const char *s) {
    sb_append_n(sb, s, strlen(s));
}

// Appends a JSON-escaped string (without outer quotes) to a StrBuf.
static void sb_append_json_escaped(StrBuf *sb, const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') sb_append(sb, "\\\"");
        else if (c == '\\') sb_append(sb, "\\\\");
        else if (c == '\n') sb_append(sb, "\\n");
        else if (c == '\r') sb_append(sb, "\\r");
        else if (c == '\t') sb_append(sb, "\\t");
        else if (c >= 32) sb_append_n(sb, (const char *)&c, 1);
    }
}

// Frees a StrBuf.
static void sb_free(StrBuf *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

// =========================================================================
// LSP transport (Content-Length headers over stdin/stdout)
// =========================================================================

// Reads a complete JSON-RPC message from stdin (NULL on EOF).
static char *lsp_read_message(void) {
    char line[512];
    size_t content_length = 0;

    while (fgets(line, sizeof(line), stdin) != NULL) {
        if (strcmp(line, "\r\n") == 0 || strcmp(line, "\n") == 0) {
            break;
        }
        if (strncmp(line, "Content-Length:", 15) == 0) {
            content_length = (size_t)strtoull(line + 15, NULL, 10);
        }
    }

    if (content_length == 0) {
        return NULL;
    }

    char *body = (char *)malloc(content_length + 1);
    if (body == NULL) {
        return NULL;
    }
    size_t got = fread(body, 1, content_length, stdin);
    if (got != content_length) {
        free(body);
        return NULL;
    }
    body[content_length] = '\0';
    return body;
}

// Sends a complete JSON-RPC message to stdout with its Content-Length header.
static void lsp_send_message(const char *json) {
    size_t len = strlen(json);
    fprintf(stdout, "Content-Length: %zu\r\n\r\n%s", len, json);
    fflush(stdout);
}

// =========================================================================
// Minimal JSON extractors (for method, id, uri, text, line, character)
// =========================================================================

// Extracts and unescapes the string value for `"key": "..."` in `json`.
static char *json_extract_string(const char *json, const char *key) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (p == NULL) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return NULL;
    p++;

    StrBuf sb = {0};
    while (*p != '\0' && *p != '"') {
        if (*p == '\\' && p[1] != '\0') {
            p++;
            switch (*p) {
                case 'n':  sb_append(&sb, "\n"); break;
                case 'r':  sb_append(&sb, "\r"); break;
                case 't':  sb_append(&sb, "\t"); break;
                case '"':  sb_append(&sb, "\""); break;
                case '\\': sb_append(&sb, "\\"); break;
                case '/':  sb_append(&sb, "/"); break;
                default:   sb_append_n(&sb, p, 1); break;
            }
            p++;
        } else {
            sb_append_n(&sb, p, 1);
            p++;
        }
    }
    if (sb.data == NULL) {
        sb_append(&sb, "");
    }
    return sb.data;
}

// Extracts an integer for `"key": 123` in `json` (returns `fallback` if absent).
static long json_extract_int(const char *json, const char *key, long fallback) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (p == NULL) return fallback;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p == '-' || isdigit((unsigned char)*p)) {
        return strtol(p, NULL, 10);
    }
    return fallback;
}

// =========================================================================
// In-memory storage for open documents
// =========================================================================

typedef struct {
    char *uri;
    char *text;
} OpenDoc;

typedef struct {
    OpenDoc *docs;
    size_t count;
} LspState;

// Updates or adds an open document in the server state.
static void lsp_set_doc(LspState *st, const char *uri, const char *text) {
    for (size_t i = 0; i < st->count; i++) {
        if (strcmp(st->docs[i].uri, uri) == 0) {
            free(st->docs[i].text);
            st->docs[i].text = strdup(text);
            return;
        }
    }
    st->docs = (OpenDoc *)realloc(st->docs, (st->count + 1) * sizeof(OpenDoc));
    st->docs[st->count].uri = strdup(uri);
    st->docs[st->count].text = strdup(text);
    st->count++;
}

// Looks up the current text of a document by its URI.
static const char *lsp_get_doc(const LspState *st, const char *uri) {
    for (size_t i = 0; i < st->count; i++) {
        if (strcmp(st->docs[i].uri, uri) == 0) {
            return st->docs[i].text;
        }
    }
    return NULL;
}

// =========================================================================
// Real-time diagnostics via the real Lexer -> Parser -> Sema pipeline
// =========================================================================

// Analyzes `source` while capturing stderr, then publishes `textDocument/publishDiagnostics`.
static void lsp_publish_diagnostics(const char *uri, const char *source) {
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        return;
    }

    fflush(stderr);
    int saved_stderr = dup(STDERR_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[1]);

    Arena arena;
    arena_init(&arena, 0);
    diag_reset();
    diag_set_compact(true);
    bool had_error = false;
    Program *prog = parser_parse_source("buffer.crx", source, &arena, &had_error);
    if (!had_error) {
        sema_check_program("buffer.crx", prog, &arena);
    }
    diag_set_compact(false);
    arena_free(&arena);

    fflush(stderr);
    dup2(saved_stderr, STDERR_FILENO);
    close(saved_stderr);

    // Read everything Parser/Sema wrote to stderr
    StrBuf err_buf = {0};
    char tmp[512];
    ssize_t nread;
    while ((nread = read(pipefd[0], tmp, sizeof(tmp))) > 0) {
        sb_append_n(&err_buf, tmp, (size_t)nread);
    }
    close(pipefd[0]);

    // Build the LSP `textDocument/publishDiagnostics` notification
    StrBuf msg = {0};
    sb_append(&msg, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"");
    sb_append_json_escaped(&msg, uri, strlen(uri));
    sb_append(&msg, "\",\"diagnostics\":[");

    bool first = true;
    if (err_buf.data != NULL) {
        const char *p = err_buf.data;
        while (*p != '\0') {
            const char *nl = strchr(p, '\n');
            size_t len = (nl != NULL) ? (size_t)(nl - p) : strlen(p);
            // Expected format: `buffer.crx:<line>:<col>: <message>`
            if (len > 11 && strncmp(p, "buffer.crx:", 11) == 0) {
                const char *q = p + 11;
                long line = strtol(q, (char **)&q, 10);
                long col = 1;
                if (*q == ':') {
                    col = strtol(q + 1, (char **)&q, 10);
                }
                if (*q == ':') q++;
                while (*q == ' ') q++;
                size_t mlen = (size_t)((p + len) - q);

                if (line < 1) line = 1;
                if (col < 1) col = 1;

                if (!first) sb_append(&msg, ",");
                first = false;

                int severity = 1;
                if (mlen >= 9 && strncmp(q, "warning: ", 9) == 0) {
                    severity = 2;
                    q += 9;
                    mlen -= 9;
                } else if (mlen >= 7 && strncmp(q, "error: ", 7) == 0) {
                    q += 7;
                    mlen -= 7;
                }

                char head[256];
                snprintf(head, sizeof(head),
                         "{\"range\":{\"start\":{\"line\":%ld,\"character\":%ld},"
                         "\"end\":{\"line\":%ld,\"character\":%ld}},"
                         "\"severity\":%d,\"source\":\"crux\",\"message\":\"",
                         line - 1, col - 1, line - 1, col + 1, severity);
                sb_append(&msg, head);
                sb_append_json_escaped(&msg, q, mlen);
                sb_append(&msg, "\"}");
            }
            if (nl == NULL) break;
            p = nl + 1;
        }
    }

    sb_append(&msg, "]}}");
    lsp_send_message(msg.data);
    sb_free(&msg);
    sb_free(&err_buf);
}

// =========================================================================
// Context-aware autocompletion (`textDocument/completion`)
// =========================================================================

// Appends a JSON completion item to `sb`.
static void add_comp_item(StrBuf *sb, bool *first, const char *label, size_t label_len,
                          int kind, const char *detail) {
    if (!*first) sb_append(sb, ",");
    *first = false;
    sb_append(sb, "{\"label\":\"");
    sb_append_json_escaped(sb, label, label_len);
    char tail[128];
    snprintf(tail, sizeof(tail), "\",\"kind\":%d,\"detail\":\"", kind);
    sb_append(sb, tail);
    sb_append_json_escaped(sb, detail, strlen(detail));
    sb_append(sb, "\"}");
}

// Extracts the identifier immediately before a `.` at `(target_line, target_col)` (0-indexed).
static bool get_dot_prefix(const char *src, long target_line, long target_col,
                           char *out_ident, size_t out_sz) {
    const char *p = src;
    long cur_line = 0;
    while (*p != '\0' && cur_line < target_line) {
        if (*p == '\n') cur_line++;
        p++;
    }
    long col = 0;
    const char *line_start = p;
    while (*p != '\0' && *p != '\n' && col < target_col) {
        p++;
        col++;
    }
    // Step back over any prefix currently being typed after '.'
    const char *q = p;
    while (q > line_start && (isalnum((unsigned char)q[-1]) || q[-1] == '_')) q--;
    if (q <= line_start || q[-1] != '.') {
        return false;
    }
    q--; // before '.'
    const char *id_end = q;
    while (q > line_start && (isalnum((unsigned char)q[-1]) || q[-1] == '_')) q--;
    size_t len = (size_t)(id_end - q);
    if (len == 0 || len >= out_sz) return false;
    memcpy(out_ident, q, len);
    out_ident[len] = '\0';
    return true;
}

// Handles `textDocument/completion` by suggesting types, keywords, symbols, and members.
static void lsp_handle_completion(long id, const char *source, long line, long col) {
    StrBuf resp = {0};
    char head[128];
    snprintf(head, sizeof(head), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":[", id);
    sb_append(&resp, head);
    bool first = true;

    Arena arena;
    arena_init(&arena, 0);
    Program *prog = NULL;
    if (source != NULL) {
        // Parse silently (stderr redirected to /dev/null)
        int devnull = open("/dev/null", O_WRONLY);
        int saved = dup(STDERR_FILENO);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        bool err = false;
        prog = parser_parse_source("buffer.crx", source, &arena, &err);
        fflush(stderr);
        dup2(saved, STDERR_FILENO);
        close(saved);
    }

    char dot_obj[128];
    if (source != NULL && get_dot_prefix(source, line, col, dot_obj, sizeof(dot_obj))) {
        if (strcmp(dot_obj, "fs") == 0) {
            add_comp_item(&resp, &first, "read", 4, 3, "fs.read(String path) -> !String");
            add_comp_item(&resp, &first, "write", 5, 3, "fs.write(String path, String content) -> !void");
            add_comp_item(&resp, &first, "exists", 6, 3, "fs.exists(String path) -> bool");
        } else {
            bool matched_symbol = false;
            if (prog != NULL) {
                // Is it an enum name? -> suggest its variants
                for (size_t i = 0; i < prog->enum_count; i++) {
                    Token en = prog->enums[i]->name;
                    if (strlen(dot_obj) == en.length && memcmp(dot_obj, en.start, en.length) == 0) {
                        for (size_t v = 0; v < prog->enums[i]->variant_count; v++) {
                            Token vt = prog->enums[i]->variants[v];
                            add_comp_item(&resp, &first, vt.start, vt.length, 20, "variante enum");
                        }
                        matched_symbol = true;
                        break;
                    }
                }
                // Is it a type name? -> suggest static members + introspection
                for (size_t i = 0; !matched_symbol && i < prog->type_count; i++) {
                    Token tn = prog->types[i]->name;
                    if (strlen(dot_obj) == tn.length && memcmp(dot_obj, tn.start, tn.length) == 0) {
                        for (size_t f = 0; f < prog->types[i]->field_count; f++) {
                            if (prog->types[i]->fields[f].is_static) {
                                Token fn = prog->types[i]->fields[f].name;
                                add_comp_item(&resp, &first, fn.start, fn.length, 5, "attribut static");
                            }
                        }
                        for (size_t m = 0; m < prog->types[i]->method_count; m++) {
                            if (prog->types[i]->methods[m].is_static) {
                                Token mn = prog->types[i]->methods[m].op.name;
                                add_comp_item(&resp, &first, mn.start, mn.length, 2, "static method");
                            }
                        }
                        add_comp_item(&resp, &first, "type_name", 9, 2, "introspection -> String");
                        add_comp_item(&resp, &first, "field_count", 11, 2, "introspection -> u64");
                        add_comp_item(&resp, &first, "fields", 6, 2, "introspection -> String");
                        add_comp_item(&resp, &first, "methods", 7, 2, "introspection -> String");
                        matched_symbol = true;
                        break;
                    }
                }
            }
            if (!matched_symbol) {
                // Common properties and methods (String, collections, file types)
                add_comp_item(&resp, &first, "len", 3, 10, "u64 (String / collection)");
                add_comp_item(&resp, &first, "cstr", 4, 10, "*u8 (zero-copy C string)");
                add_comp_item(&resp, &first, "contains", 8, 2, "String.contains(sub) -> bool");
                add_comp_item(&resp, &first, "starts_with", 11, 2, "String.starts_with(prefix) -> bool");
                add_comp_item(&resp, &first, "ends_with", 9, 2, "String.ends_with(suffix) -> bool");
                add_comp_item(&resp, &first, "trim", 4, 2, "String.trim() -> String");
                add_comp_item(&resp, &first, "split", 5, 2, "String.split(sep) -> List<String>");
                add_comp_item(&resp, &first, "parse_i32", 9, 2, "String.parse_i32() -> !i32");
                add_comp_item(&resp, &first, "parse_f64", 9, 2, "String.parse_f64() -> !f64");
                add_comp_item(&resp, &first, "push", 4, 2, "List / Stack / Queue");
                add_comp_item(&resp, &first, "pop", 3, 2, "List / Stack / Queue -> ?T");
                add_comp_item(&resp, &first, "peek", 4, 2, "List / Stack / Queue -> ?T");
                add_comp_item(&resp, &first, "set", 3, 2, "Dict.set(k, v)");
                add_comp_item(&resp, &first, "get", 3, 2, "Dict.get(k) -> ?V");
                add_comp_item(&resp, &first, "has", 3, 2, "Dict / Set -> bool");
                add_comp_item(&resp, &first, "add", 3, 2, "Set.add(v) -> bool");
                add_comp_item(&resp, &first, "remove", 6, 2, "Dict / Set -> bool");
                add_comp_item(&resp, &first, "is_empty", 8, 2, "collection -> bool");
                add_comp_item(&resp, &first, "clear", 5, 2, "collection -> void");
                add_comp_item(&resp, &first, "reserve", 7, 2, "List.reserve(cap) -> void");
                if (prog != NULL) {
                    for (size_t i = 0; i < prog->type_count; i++) {
                        for (size_t f = 0; f < prog->types[i]->field_count; f++) {
                            if (!prog->types[i]->fields[f].is_static) {
                                Token fn = prog->types[i]->fields[f].name;
                                add_comp_item(&resp, &first, fn.start, fn.length, 5, "attribut");
                            }
                        }
                        for (size_t m = 0; m < prog->types[i]->method_count; m++) {
                            if (!prog->types[i]->methods[m].is_static) {
                                Token mn = prog->types[i]->methods[m].op.name;
                                add_comp_item(&resp, &first, mn.start, mn.length, 2, "method");
                            }
                        }
                    }
                }
            }
        }
    } else {
        // General completion: primitive types, collections, keywords, built-ins, and symbols
        static const char *PRIMS[] = {
            "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64",
            "f32", "f64", "bool", "char", "void", "String",
            "List", "Dict", "Set", "Stack", "Queue", "Equatable", "Comparable"
        };
        for (size_t i = 0; i < sizeof(PRIMS) / sizeof(PRIMS[0]); i++) {
            add_comp_item(&resp, &first, PRIMS[i], strlen(PRIMS[i]), 25, "type Crux");
        }
        static const char *KWS[] = {
            "var", "const", "op", "type", "mixin", "enum", "extend", "use",
            "import", "extern", "mem", "static", "if", "else", "for", "in",
            "switch", "case", "default", "break", "continue", "return", "catch",
            "self", "none", "true", "false"
        };
        for (size_t i = 0; i < sizeof(KWS) / sizeof(KWS[0]); i++) {
            add_comp_item(&resp, &first, KWS[i], strlen(KWS[i]), 14, "keyword");
        }
        add_comp_item(&resp, &first, "print", 5, 3, "print(String) -> void");
        add_comp_item(&resp, &first, "input", 5, 3, "input() -> !String");
        add_comp_item(&resp, &first, "error", 5, 3, "error(String) -> Error");
        add_comp_item(&resp, &first, "fs", 2, 9, "module I/O (read, write, exists)");

        if (prog != NULL) {
            for (size_t i = 0; i < prog->enum_count; i++) {
                Token en = prog->enums[i]->name;
                add_comp_item(&resp, &first, en.start, en.length, 13, "enum");
            }
            for (size_t i = 0; i < prog->type_count; i++) {
                Token tn = prog->types[i]->name;
                add_comp_item(&resp, &first, tn.start, tn.length, 7, "type");
            }
            for (size_t i = 0; i < prog->mixin_count; i++) {
                Token mn = prog->mixins[i]->name;
                add_comp_item(&resp, &first, mn.start, mn.length, 8, "mixin");
            }
            for (size_t i = 0; i < prog->op_count; i++) {
                Token on = prog->ops[i]->name;
                add_comp_item(&resp, &first, on.start, on.length, 3, "op");
            }
        }
    }

    arena_free(&arena);
    sb_append(&resp, "]}");
    lsp_send_message(resp.data);
    sb_free(&resp);
}

// Extracts the identifier under the cursor at `(target_line, target_col)`.
static bool get_word_at(const char *src, long target_line, long target_col,
                        char *out, size_t out_sz) {
    const char *p = src;
    long cur_line = 0;
    while (*p != '\0' && cur_line < target_line) {
        if (*p == '\n') cur_line++;
        p++;
    }
    const char *line_start = p;
    long col = 0;
    while (*p != '\0' && *p != '\n' && col < target_col) {
        p++;
        col++;
    }
    const char *s = p;
    while (s > line_start && (isalnum((unsigned char)s[-1]) || s[-1] == '_')) s--;
    const char *e = p;
    while (*e != '\0' && (isalnum((unsigned char)*e) || *e == '_')) e++;
    size_t len = (size_t)(e - s);
    if (len == 0) {
        // Also allow hover on prefix modifiers `?`, `!`, `*`
        if (*p == '?' || *p == '!' || *p == '*') {
            out[0] = *p;
            out[1] = '\0';
            return true;
        }
        if (p > line_start && (p[-1] == '?' || p[-1] == '!' || p[-1] == '*')) {
            out[0] = p[-1];
            out[1] = '\0';
            return true;
        }
        return false;
    }
    if (len >= out_sz) return false;
    memcpy(out, s, len);
    out[len] = '\0';
    return true;
}

// Formats a syntactic TypeExpr into a StrBuf (for rich Hover display).
static void sb_append_type_expr(StrBuf *sb, const TypeExpr *t) {
    if (t == NULL) { sb_append(sb, "?"); return; }
    switch (t->kind) {
        case TYPE_SIMPLE:
            sb_append_n(sb, t->as.simple.name.start, t->as.simple.name.length);
            break;
        case TYPE_GENERIC:
            sb_append_n(sb, t->as.generic.name.start, t->as.generic.name.length);
            sb_append(sb, "<");
            for (size_t i = 0; i < t->as.generic.arg_count; i++) {
                if (i > 0) sb_append(sb, ", ");
                sb_append_type_expr(sb, t->as.generic.type_args[i]);
            }
            sb_append(sb, ">");
            break;
        case TYPE_POINTER:
            sb_append(sb, "*");
            sb_append_type_expr(sb, t->as.modifier.inner);
            break;
        case TYPE_OPTIONAL:
            sb_append(sb, "?");
            sb_append_type_expr(sb, t->as.modifier.inner);
            break;
        case TYPE_FALLIBLE:
            sb_append(sb, "!");
            sb_append_type_expr(sb, t->as.modifier.inner);
            break;
        case TYPE_FUNC:
            sb_append(sb, "op ");
            sb_append_type_expr(sb, t->as.func.return_type);
            sb_append(sb, "(");
            for (size_t i = 0; i < t->as.func.param_count; i++) {
                if (i > 0) sb_append(sb, ", ");
                sb_append_type_expr(sb, t->as.func.param_types[i]);
            }
            sb_append(sb, ")");
            break;
    }
}

// Searches for a local `var`/`const` declaration named `word` inside a Stmt.
static bool find_var_decl_in_stmt(const Stmt *stmt, const char *word, StrBuf *out) {
    if (stmt == NULL) return false;
    switch (stmt->kind) {
        case STMT_VAR_DECL:
            if (strlen(word) == stmt->as.var_decl.name.length &&
                memcmp(word, stmt->as.var_decl.name.start, stmt->as.var_decl.name.length) == 0) {
                sb_append(out, stmt->as.var_decl.is_const ? "const " : "var ");
                sb_append_type_expr(out, stmt->as.var_decl.type);
                sb_append(out, " ");
                sb_append_n(out, stmt->as.var_decl.name.start, stmt->as.var_decl.name.length);
                return true;
            }
            return false;
        case STMT_BLOCK:
            for (size_t i = 0; i < stmt->as.block.count; i++) {
                if (find_var_decl_in_stmt(stmt->as.block.stmts[i], word, out)) return true;
            }
            return false;
        case STMT_MEM:
            return find_var_decl_in_stmt(stmt->as.mem_stmt.body, word, out);
        case STMT_IF:
            return find_var_decl_in_stmt(stmt->as.if_stmt.then_branch, word, out) ||
                   find_var_decl_in_stmt(stmt->as.if_stmt.else_branch, word, out);
        case STMT_FOR_RANGE:
            if (strlen(word) == stmt->as.for_range.var_name.length &&
                memcmp(word, stmt->as.for_range.var_name.start, stmt->as.for_range.var_name.length) == 0) {
                sb_append(out, "for var ");
                sb_append_type_expr(out, stmt->as.for_range.var_type);
                sb_append(out, " ");
                sb_append_n(out, stmt->as.for_range.var_name.start, stmt->as.for_range.var_name.length);
                return true;
            }
            return find_var_decl_in_stmt(stmt->as.for_range.body, word, out);
        case STMT_FOR_IN:
            if (strlen(word) == stmt->as.for_in.var_name.length &&
                memcmp(word, stmt->as.for_in.var_name.start, stmt->as.for_in.var_name.length) == 0) {
                sb_append(out, "for var ");
                sb_append_type_expr(out, stmt->as.for_in.var_type);
                sb_append(out, " ");
                sb_append_n(out, stmt->as.for_in.var_name.start, stmt->as.for_in.var_name.length);
                return true;
            }
            return find_var_decl_in_stmt(stmt->as.for_in.body, word, out);
        case STMT_FOR_COND:
            return find_var_decl_in_stmt(stmt->as.for_cond.body, word, out);
        case STMT_FOR_INF:
            return find_var_decl_in_stmt(stmt->as.for_inf.body, word, out);
        case STMT_SWITCH:
            for (size_t i = 0; i < stmt->as.switch_stmt.case_count; i++) {
                if (find_var_decl_in_stmt(stmt->as.switch_stmt.cases[i].body, word, out)) return true;
            }
            return find_var_decl_in_stmt(stmt->as.switch_stmt.default_body, word, out);
        default:
            return false;
    }
}

// Formats an `op Ret name(Type p1, ...)` signature into `out`.
static void sb_append_op_sig(StrBuf *out, const OpDecl *op) {
    if (op->is_extern) sb_append(out, "extern \"C\" ");
    sb_append(out, "op ");
    sb_append_type_expr(out, op->return_type);
    sb_append(out, " ");
    sb_append_n(out, op->name.start, op->name.length);
    sb_append(out, "(");
    for (size_t i = 0; i < op->param_count; i++) {
        if (i > 0) sb_append(out, ", ");
        sb_append_type_expr(out, op->params[i].type);
        sb_append(out, " ");
        sb_append_n(out, op->params[i].name.start, op->params[i].name.length);
        if (op->params[i].default_value != NULL) {
            sb_append(out, " = ...");
        }
    }
    sb_append(out, ")");
}

// Handles `textDocument/hover` with rich documentation for any keyword, type, or symbol.
static void lsp_handle_hover(long id, const char *source, long line, long col) {
    char word[128];
    if (source == NULL || !get_word_at(source, line, col, word, sizeof(word))) {
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    StrBuf sig = {0};
    const char *doc = NULL;

    // 1. Documentation for keywords, primitive types, collections, and built-ins
    static const struct { const char *kw; const char *code; const char *desc; } DOCS[] = {
        { "?",          "modifier ?T / ?*T",        "Optional type (Null-Safety): holds a value of type `T` or `none`. Unwrap safely with `else`." },
        { "!",          "modifier !T / op !",       "Fallible return type `!T` (handled with `catch err { ... }`), or boolean negation `!cond`." },
        { "*",          "modifier *T / op *",       "Non-null pointer `*T` (address with `&x`, dereference `*ptr`), or multiplication." },
        { "i8",         "primitive type i8",        "Signed 8-bit integer (-128 .. 127)." },
        { "i16",        "primitive type i16",       "Signed 16-bit integer (-32,768 .. 32,767)." },
        { "i32",        "primitive type i32",       "Signed 32-bit integer." },
        { "i64",        "primitive type i64",       "Signed 64-bit integer." },
        { "u8",         "primitive type u8",        "Unsigned 8-bit integer (0 .. 255)." },
        { "u16",        "primitive type u16",       "Unsigned 16-bit integer (0 .. 65,535)." },
        { "u32",        "primitive type u32",       "Unsigned 32-bit integer." },
        { "u64",        "primitive type u64",       "Unsigned 64-bit integer (used by .len)." },
        { "f32",        "primitive type f32",       "IEEE 754 single-precision floating point (32-bit)." },
        { "f64",        "primitive type f64",       "IEEE 754 double-precision floating point (64-bit)." },
        { "bool",       "primitive type bool",      "Boolean: `true` or `false`." },
        { "char",       "primitive type char",      "ASCII character / byte." },
        { "void",       "primitive type void",      "Absence of return value for an `op` function." },
        { "String",     "builtin type String",      "Safe UTF-8 string (`{ data, len }`). Properties: `.len`, `.cstr`. Methods: `.is_empty()`, `.contains()`, `.starts_with()`, `.ends_with()`, `.trim()`, `.split()`, `.parse_i32()`, `.parse_f64()`." },
        { "List",       "collection List<T>",       "Typed dynamic array allocated in the active arena. Methods: `.push`, `.pop`, `.peek`, `.reserve`, `.clear`, `.is_empty`, `.len`, `[i]`." },
        { "Dict",       "collection Dict<K, V>",    "Generic key -> value hash table. Methods: `.set`, `.get` (?V), `.has`, `.remove`, `.clear`, `.is_empty`, `.len`." },
        { "Set",        "collection Set<T>",        "Generic set of unique values in O(1). Methods: `.add`, `.has`, `.remove`, `.clear`, `.is_empty`, `.len`." },
        { "Stack",      "collection Stack<T>",      "Typed LIFO stack. Methods: `.push`, `.pop` (?T), `.peek` (?T), `.clear`, `.is_empty`, `.len`." },
        { "Queue",      "collection Queue<T>",      "FIFO queue (O(1) ring buffer). Methods: `.push`, `.pop` (?T), `.peek` (?T), `.clear`, `.is_empty`, `.len`." },
        { "Equatable",  "standard mixin Equatable", "Enables `==` and `!=` on a `type`. Requires `+op bool eq(Self other)`." },
        { "Comparable", "standard mixin Comparable","Enables `<`, `<=`, `>`, `>=`, `==`, `!=` on a `type`. Requires `+op i32 cmp(Self other)`." },
        { "var",        "keyword var",              "Declares a mutable variable (`var Type name = value`)." },
        { "const",      "keyword const",            "Declares an immutable constant (`const Type name = value`)." },
        { "op",         "keyword op",               "Declares a function or method (`op Return name(Params) { ... }`)." },
        { "type",       "keyword type",             "Declares a class/struct (`type Name [: Parent] { ... }`). Private by default, `+` for public." },
        { "mixin",      "keyword mixin",            "Declares a reusable block of fields/methods, included via `use Name`." },
        { "use",        "keyword use",              "Injects a `mixin` into a `type` at compile time (zero overhead)." },
        { "enum",       "keyword enum",             "Declares a strongly-typed enumeration (`enum Name { A, B }`)." },
        { "extend",     "keyword extend",           "Adds methods to an existing `type` or primitive (`extend i32 { ... }`)." },
        { "static",     "keyword static",           "Declares a class field or method accessed via `TypeName.member`." },
        { "mem",        "keyword mem",              "Opens a local memory arena: everything allocated inside is freed in O(1) on exit." },
        { "import",     "keyword import",           "Imports a Crux module (`import \"file.crx\"`, `import name`, or `import std/math`) with deduplication." },
        { "extern",     "keyword extern \"C\"",     "Declares external C function prototypes (FFI)." },
        { "self",       "keyword self",             "Reference to the current instance (`*Type` in methods, value in `extend`)." },
        { "none",       "value none",               "Absence of value for an optional `?T` or nullable pointer `?*T`." },
        { "catch",      "keyword catch",            "Explicitly handles an error returned by a fallible `!T` function." },
        { "switch",     "keyword switch",           "Branching without fallthrough, with exhaustiveness checking on `enum`." },
        { "for",        "keyword for",              "Crux's single loop construct: `for (i32 i in 0..n)`, `for (T x in list)`, `for (cond)`, `for ()`." },
        { "print",      "op void print(String s)",  "Prints a string or a `type` with `to_s()` without an automatic newline." },
        { "input",      "op !String input()",       "Reads a line from standard input (`stdin`) in the active arena." },
        { "error",      "op Error error(String msg)","Creates a typed error to return from a `!T` function." },
        { "fs",         "builtin module fs",        "Filesystem I/O: `fs.read(path) -> !String`, `fs.write(path, text) -> !void`, `fs.exists(path) -> bool`." },
        { "len",        "property .len -> u64",     "O(1) length of a `String` (bytes) or collection (`List`, `Dict`, `Set`, `Stack`, `Queue`)." },
        { "cstr",       "property .cstr -> *u8",    "Zero-copy NUL-terminated C pointer for a `String` (for `extern \"C\"` FFI)." },
        { "type_name",  "introspection .type_name() -> String", "Returns the `type` name at compile time (zero cost)." },
        { "field_count","introspection .field_count() -> u64",  "Returns the number of instance fields on the `type` (including inherited)." },
        { "fields",     "introspection .fields() -> String",    "Returns the list of instance field names on the `type`." },
        { "methods",    "introspection .methods() -> String",   "Returns the list of method names on the `type`." }
    };

    for (size_t i = 0; i < sizeof(DOCS) / sizeof(DOCS[0]); i++) {
        if (strcmp(word, DOCS[i].kw) == 0) {
            sb_append(&sig, DOCS[i].code);
            doc = DOCS[i].desc;
            break;
        }
    }

    // 2. Otherwise, search symbols declared in the file (op, type, enum, mixin, variables)
    if (sig.len == 0) {
        Arena arena;
        arena_init(&arena, 0);
        int devnull = open("/dev/null", O_WRONLY);
        int saved = dup(STDERR_FILENO);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        bool err = false;
        Program *prog = parser_parse_source("buffer.crx", source, &arena, &err);
        fflush(stderr);
        dup2(saved, STDERR_FILENO);
        close(saved);

        for (size_t i = 0; sig.len == 0 && i < prog->op_count; i++) {
            Token on = prog->ops[i]->name;
            if (strlen(word) == on.length && memcmp(word, on.start, on.length) == 0) {
                sb_append_op_sig(&sig, prog->ops[i]);
            }
        }
        for (size_t i = 0; sig.len == 0 && i < prog->type_count; i++) {
            const TypeDecl *td = prog->types[i];
            if (strlen(word) == td->name.length && memcmp(word, td->name.start, td->name.length) == 0) {
                sb_append(&sig, "type ");
                sb_append_n(&sig, td->name.start, td->name.length);
                if (td->has_parent) {
                    sb_append(&sig, " : ");
                    sb_append_n(&sig, td->parent_name.start, td->parent_name.length);
                }
                char extra[96];
                snprintf(extra, sizeof(extra), " // %zu field(s), %zu method(s)",
                         td->field_count, td->method_count);
                sb_append(&sig, extra);
                break;
            }
            for (size_t f = 0; sig.len == 0 && f < td->field_count; f++) {
                Token fn = td->fields[f].name;
                if (strlen(word) == fn.length && memcmp(word, fn.start, fn.length) == 0) {
                    sb_append(&sig, td->fields[f].is_public ? "+" : "-");
                    if (td->fields[f].is_static) sb_append(&sig, "static ");
                    sb_append(&sig, td->fields[f].is_const ? "const " : "var ");
                    sb_append_type_expr(&sig, td->fields[f].type);
                    sb_append(&sig, " ");
                    sb_append_n(&sig, td->name.start, td->name.length);
                    sb_append(&sig, ".");
                    sb_append_n(&sig, fn.start, fn.length);
                }
            }
            for (size_t m = 0; sig.len == 0 && m < td->method_count; m++) {
                Token mn = td->methods[m].op.name;
                if (strlen(word) == mn.length && memcmp(word, mn.start, mn.length) == 0) {
                    sb_append(&sig, td->methods[m].is_public ? "+" : "-");
                    if (td->methods[m].is_static) sb_append(&sig, "static ");
                    sb_append_op_sig(&sig, &td->methods[m].op);
                }
            }
        }
        for (size_t i = 0; sig.len == 0 && i < prog->enum_count; i++) {
            const EnumDecl *en = prog->enums[i];
            if (strlen(word) == en->name.length && memcmp(word, en->name.start, en->name.length) == 0) {
                sb_append(&sig, "enum ");
                sb_append_n(&sig, en->name.start, en->name.length);
                sb_append(&sig, " { ");
                for (size_t v = 0; v < en->variant_count; v++) {
                    if (v > 0) sb_append(&sig, ", ");
                    sb_append_n(&sig, en->variants[v].start, en->variants[v].length);
                }
                sb_append(&sig, " }");
                break;
            }
            for (size_t v = 0; sig.len == 0 && v < en->variant_count; v++) {
                if (strlen(word) == en->variants[v].length &&
                    memcmp(word, en->variants[v].start, en->variants[v].length) == 0) {
                    sb_append(&sig, "enum ");
                    sb_append_n(&sig, en->name.start, en->name.length);
                    sb_append(&sig, ".");
                    sb_append_n(&sig, en->variants[v].start, en->variants[v].length);
                }
            }
        }
        for (size_t i = 0; sig.len == 0 && i < prog->mixin_count; i++) {
            const MixinDecl *mx = prog->mixins[i];
            if (strlen(word) == mx->name.length && memcmp(word, mx->name.start, mx->name.length) == 0) {
                sb_append(&sig, "mixin ");
                sb_append_n(&sig, mx->name.start, mx->name.length);
            }
        }
        // Parameters and local variables in `op` functions
        for (size_t i = 0; sig.len == 0 && i < prog->op_count; i++) {
            const OpDecl *op = prog->ops[i];
            for (size_t p = 0; sig.len == 0 && p < op->param_count; p++) {
                Token pn = op->params[p].name;
                if (strlen(word) == pn.length && memcmp(word, pn.start, pn.length) == 0) {
                    sb_append(&sig, "param ");
                    sb_append_type_expr(&sig, op->params[p].type);
                    sb_append(&sig, " ");
                    sb_append_n(&sig, pn.start, pn.length);
                }
            }
            if (sig.len == 0 && op->body != NULL) {
                find_var_decl_in_stmt(op->body, word, &sig);
            }
        }
        // Parameters and local variables in `type` constructors and methods
        for (size_t i = 0; sig.len == 0 && i < prog->type_count; i++) {
            const TypeDecl *td = prog->types[i];
            if (td->ctor != NULL) {
                for (size_t p = 0; sig.len == 0 && p < td->ctor->param_count; p++) {
                    Token pn = td->ctor->params[p].name;
                    if (strlen(word) == pn.length && memcmp(word, pn.start, pn.length) == 0) {
                        sb_append(&sig, "param ");
                        sb_append_type_expr(&sig, td->ctor->params[p].type);
                        sb_append(&sig, " ");
                        sb_append_n(&sig, pn.start, pn.length);
                    }
                }
                if (sig.len == 0) find_var_decl_in_stmt(td->ctor->body, word, &sig);
            }
            for (size_t m = 0; sig.len == 0 && m < td->method_count; m++) {
                const OpDecl *op = &td->methods[m].op;
                for (size_t p = 0; sig.len == 0 && p < op->param_count; p++) {
                    Token pn = op->params[p].name;
                    if (strlen(word) == pn.length && memcmp(word, pn.start, pn.length) == 0) {
                        sb_append(&sig, "param ");
                        sb_append_type_expr(&sig, op->params[p].type);
                        sb_append(&sig, " ");
                        sb_append_n(&sig, pn.start, pn.length);
                    }
                }
                if (sig.len == 0 && op->body != NULL) find_var_decl_in_stmt(op->body, word, &sig);
            }
        }
        arena_free(&arena);
    }

    if (sig.len == 0) {
        sb_free(&sig);
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    StrBuf resp = {0};
    char head[128];
    snprintf(head, sizeof(head),
             "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":\"```crux\\n",
             id);
    sb_append(&resp, head);
    sb_append_json_escaped(&resp, sig.data, sig.len);
    sb_append(&resp, "\\n```");
    if (doc != NULL) {
        sb_append(&resp, "\\n\\n");
        sb_append_json_escaped(&resp, doc, strlen(doc));
    }
    sb_append(&resp, "\"}}}");
    lsp_send_message(resp.data);
    sb_free(&resp);
    sb_free(&sig);
}

// Handles `textDocument/definition` (Ctrl+Click) to jump to a symbol's declaration.
static void lsp_handle_definition(long id, const char *uri, const char *source, long line, long col) {
    char word[128];
    if (source == NULL || uri == NULL || !get_word_at(source, line, col, word, sizeof(word))) {
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    Arena arena;
    arena_init(&arena, 0);
    int devnull = open("/dev/null", O_WRONLY);
    int saved = dup(STDERR_FILENO);
    if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
    bool err = false;
    Program *prog = parser_parse_source("buffer.crx", source, &arena, &err);
    fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);

    int found_line = -1;
    int found_col = 1;
    for (size_t i = 0; found_line < 0 && i < prog->op_count; i++) {
        Token n = prog->ops[i]->name;
        if (strlen(word) == n.length && memcmp(word, n.start, n.length) == 0) {
            found_line = n.line; found_col = n.col;
        }
    }
    for (size_t i = 0; found_line < 0 && i < prog->type_count; i++) {
        Token n = prog->types[i]->name;
        if (strlen(word) == n.length && memcmp(word, n.start, n.length) == 0) {
            found_line = n.line; found_col = n.col;
        }
    }
    for (size_t i = 0; found_line < 0 && i < prog->enum_count; i++) {
        Token n = prog->enums[i]->name;
        if (strlen(word) == n.length && memcmp(word, n.start, n.length) == 0) {
            found_line = n.line; found_col = n.col;
        }
    }
    for (size_t i = 0; found_line < 0 && i < prog->mixin_count; i++) {
        Token n = prog->mixins[i]->name;
        if (strlen(word) == n.length && memcmp(word, n.start, n.length) == 0) {
            found_line = n.line; found_col = n.col;
        }
    }
    arena_free(&arena);

    if (found_line < 1) {
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    StrBuf resp = {0};
    char head[128];
    snprintf(head, sizeof(head), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{\"uri\":\"", id);
    sb_append(&resp, head);
    sb_append_json_escaped(&resp, uri, strlen(uri));
    char range[192];
    snprintf(range, sizeof(range),
             "\",\"range\":{\"start\":{\"line\":%d,\"character\":%d},"
             "\"end\":{\"line\":%d,\"character\":%d}}}}",
             found_line - 1, found_col > 0 ? found_col - 1 : 0,
             found_line - 1, found_col + (int)strlen(word));
    sb_append(&resp, range);
    lsp_send_message(resp.data);
    sb_free(&resp);
}

// Appends a DocumentSymbol (Outline) entry to the JSON buffer.
static void add_doc_symbol(StrBuf *sb, bool *first, const char *name, size_t nlen, int kind, int line) {
    if (!*first) sb_append(sb, ",");
    *first = false;
    int l = (line > 0) ? line - 1 : 0;
    sb_append(sb, "{\"name\":\"");
    sb_append_json_escaped(sb, name, nlen);
    char tail[320];
    snprintf(tail, sizeof(tail),
             "\",\"kind\":%d,\"range\":{\"start\":{\"line\":%d,\"character\":0},"
             "\"end\":{\"line\":%d,\"character\":80}},\"selectionRange\":"
             "{\"start\":{\"line\":%d,\"character\":0},\"end\":{\"line\":%d,\"character\":%zu}}}",
             kind, l, l, l, l, nlen);
    sb_append(sb, tail);
}

// Handles `textDocument/documentSymbol` (VS Code Outline).
static void lsp_handle_document_symbol(long id, const char *source) {
    StrBuf resp = {0};
    char head[128];
    snprintf(head, sizeof(head), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":[", id);
    sb_append(&resp, head);
    bool first = true;

    if (source != NULL) {
        Arena arena;
        arena_init(&arena, 0);
        int devnull = open("/dev/null", O_WRONLY);
        int saved = dup(STDERR_FILENO);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        bool err = false;
        Program *prog = parser_parse_source("buffer.crx", source, &arena, &err);
        fflush(stderr);
        dup2(saved, STDERR_FILENO);
        close(saved);

        for (size_t i = 0; i < prog->enum_count; i++) {
            Token n = prog->enums[i]->name;
            add_doc_symbol(&resp, &first, n.start, n.length, 10, n.line); // Enum
        }
        for (size_t i = 0; i < prog->mixin_count; i++) {
            Token n = prog->mixins[i]->name;
            add_doc_symbol(&resp, &first, n.start, n.length, 11, n.line); // Interface/Mixin
        }
        for (size_t i = 0; i < prog->type_count; i++) {
            Token n = prog->types[i]->name;
            add_doc_symbol(&resp, &first, n.start, n.length, 5, n.line); // Class/Type
        }
        for (size_t i = 0; i < prog->op_count; i++) {
            Token n = prog->ops[i]->name;
            add_doc_symbol(&resp, &first, n.start, n.length, 12, n.line); // Function
        }
        arena_free(&arena);
    }

    sb_append(&resp, "]}");
    lsp_send_message(resp.data);
    sb_free(&resp);
}

// Handles `textDocument/signatureHelp` (shows parameters while typing `foo(`).
static void lsp_handle_signature_help(long id, const char *source, long line, long col) {
    if (source == NULL) {
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    // Walk backward from the cursor to the enclosing '(' while counting commas
    const char *p = source;
    long cur_line = 0;
    while (*p != '\0' && cur_line < line) {
        if (*p == '\n') cur_line++;
        p++;
    }
    const char *line_start = p;
    long c = 0;
    while (*p != '\0' && *p != '\n' && c < col) { p++; c++; }

    int depth = 0;
    int active_param = 0;
    const char *q = p;
    while (q > line_start) {
        q--;
        if (*q == ')') depth++;
        else if (*q == '(') {
            if (depth == 0) break;
            depth--;
        } else if (*q == ',' && depth == 0) {
            active_param++;
        }
    }
    if (*q != '(') {
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    // Extract the function name immediately before '('
    const char *id_end = q;
    while (id_end > line_start && id_end[-1] == ' ') id_end--;
    const char *id_start = id_end;
    while (id_start > line_start && (isalnum((unsigned char)id_start[-1]) || id_start[-1] == '_')) id_start--;
    size_t fn_len = (size_t)(id_end - id_start);
    if (fn_len == 0 || fn_len >= 128) {
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }
    char fn_name[128];
    memcpy(fn_name, id_start, fn_len);
    fn_name[fn_len] = '\0';

    StrBuf sig = {0};
    if (strcmp(fn_name, "print") == 0) sb_append(&sig, "op void print(String s)");
    else if (strcmp(fn_name, "error") == 0) sb_append(&sig, "op Error error(String msg)");
    else if (strcmp(fn_name, "read") == 0) sb_append(&sig, "op !String fs.read(String path)");
    else if (strcmp(fn_name, "write") == 0) sb_append(&sig, "op !void fs.write(String path, String content)");
    else if (strcmp(fn_name, "exists") == 0) sb_append(&sig, "op bool fs.exists(String path)");
    else {
        Arena arena;
        arena_init(&arena, 0);
        int devnull = open("/dev/null", O_WRONLY);
        int saved = dup(STDERR_FILENO);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        bool err = false;
        Program *prog = parser_parse_source("buffer.crx", source, &arena, &err);
        fflush(stderr);
        dup2(saved, STDERR_FILENO);
        close(saved);

        for (size_t i = 0; sig.len == 0 && i < prog->op_count; i++) {
            Token on = prog->ops[i]->name;
            if (fn_len == on.length && memcmp(fn_name, on.start, on.length) == 0) {
                sb_append_op_sig(&sig, prog->ops[i]);
            }
        }
        for (size_t i = 0; sig.len == 0 && i < prog->type_count; i++) {
            const TypeDecl *td = prog->types[i];
            if (fn_len == td->name.length && memcmp(fn_name, td->name.start, td->name.length) == 0) {
                sb_append_n(&sig, td->name.start, td->name.length);
                sb_append(&sig, "(");
                if (td->ctor != NULL) {
                    for (size_t k = 0; k < td->ctor->param_count; k++) {
                        if (k > 0) sb_append(&sig, ", ");
                        sb_append_type_expr(&sig, td->ctor->params[k].type);
                        sb_append(&sig, " ");
                        sb_append_n(&sig, td->ctor->params[k].name.start, td->ctor->params[k].name.length);
                        if (td->ctor->params[k].default_value != NULL) {
                            sb_append(&sig, " = ...");
                        }
                    }
                }
                sb_append(&sig, ")");
            }
            for (size_t m = 0; sig.len == 0 && m < td->method_count; m++) {
                Token mn = td->methods[m].op.name;
                if (fn_len == mn.length && memcmp(fn_name, mn.start, mn.length) == 0) {
                    sb_append_op_sig(&sig, &td->methods[m].op);
                }
            }
        }
        arena_free(&arena);
    }

    if (sig.len == 0) {
        sb_free(&sig);
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    StrBuf resp = {0};
    char head[160];
    snprintf(head, sizeof(head),
             "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{\"signatures\":[{\"label\":\"", id);
    sb_append(&resp, head);
    sb_append_json_escaped(&resp, sig.data, sig.len);
    char tail[96];
    snprintf(tail, sizeof(tail), "\"}],\"activeSignature\":0,\"activeParameter\":%d}}", active_param);
    sb_append(&resp, tail);
    lsp_send_message(resp.data);
    sb_free(&resp);
    sb_free(&sig);
}

// Handles `textDocument/formatting` by returning the document formatted by `crux_format_source`.
static void lsp_handle_formatting(long id, const char *source) {
    if (source == NULL) {
        char empty[96];
        snprintf(empty, sizeof(empty), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":[]}", id);
        lsp_send_message(empty);
        return;
    }
    char *formatted = crux_format_source(source);
    // Count lines in the original document to cover the entire file
    long line_count = 1;
    for (const char *p = source; *p != '\0'; p++) {
        if (*p == '\n') line_count++;
    }

    StrBuf resp = {0};
    char head[192];
    snprintf(head, sizeof(head),
             "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":[{\"range\":{\"start\":{\"line\":0,\"character\":0},"
             "\"end\":{\"line\":%ld,\"character\":0}},\"newText\":\"",
             id, line_count + 1);
    sb_append(&resp, head);
    sb_append_json_escaped(&resp, formatted, strlen(formatted));
    sb_append(&resp, "\"}]}");
    lsp_send_message(resp.data);
    sb_free(&resp);
    free(formatted);
}

// =========================================================================
// Main loop of the LSP server (`crux lsp`)
// =========================================================================

int lsp_run_server(void) {
    LspState state = {0};
    bool running = true;

    while (running) {
        char *msg = lsp_read_message();
        if (msg == NULL) {
            break;
        }

        char *method = json_extract_string(msg, "method");
        long id = json_extract_int(msg, "id", -1);

        if (method != NULL) {
            if (strcmp(method, "initialize") == 0) {
                char resp[512];
                snprintf(resp, sizeof(resp),
                         "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{\"capabilities\":{"
                         "\"textDocumentSync\":1,"
                         "\"completionProvider\":{\"triggerCharacters\":[\".\"]},"
                         "\"hoverProvider\":true,"
                         "\"definitionProvider\":true,"
                         "\"documentSymbolProvider\":true,"
                         "\"documentFormattingProvider\":true,"
                         "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]}}}}",
                         id);
                lsp_send_message(resp);
            } else if (strcmp(method, "shutdown") == 0) {
                char resp[128];
                snprintf(resp, sizeof(resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
                lsp_send_message(resp);
            } else if (strcmp(method, "exit") == 0) {
                running = false;
            } else if (strcmp(method, "textDocument/didOpen") == 0 ||
                       strcmp(method, "textDocument/didChange") == 0) {
                char *uri = json_extract_string(msg, "uri");
                char *text = json_extract_string(msg, "text");
                if (uri != NULL && text != NULL) {
                    lsp_set_doc(&state, uri, text);
                    lsp_publish_diagnostics(uri, text);
                }
                free(uri);
                free(text);
            } else if (strcmp(method, "textDocument/completion") == 0) {
                char *uri = json_extract_string(msg, "uri");
                long line = json_extract_int(msg, "line", 0);
                long character = json_extract_int(msg, "character", 0);
                const char *doc = (uri != NULL) ? lsp_get_doc(&state, uri) : NULL;
                lsp_handle_completion(id, doc, line, character);
                free(uri);
            } else if (strcmp(method, "textDocument/hover") == 0) {
                char *uri = json_extract_string(msg, "uri");
                long line = json_extract_int(msg, "line", 0);
                long character = json_extract_int(msg, "character", 0);
                const char *doc = (uri != NULL) ? lsp_get_doc(&state, uri) : NULL;
                lsp_handle_hover(id, doc, line, character);
                free(uri);
            } else if (strcmp(method, "textDocument/definition") == 0) {
                char *uri = json_extract_string(msg, "uri");
                long line = json_extract_int(msg, "line", 0);
                long character = json_extract_int(msg, "character", 0);
                const char *doc = (uri != NULL) ? lsp_get_doc(&state, uri) : NULL;
                lsp_handle_definition(id, uri, doc, line, character);
                free(uri);
            } else if (strcmp(method, "textDocument/documentSymbol") == 0) {
                char *uri = json_extract_string(msg, "uri");
                const char *doc = (uri != NULL) ? lsp_get_doc(&state, uri) : NULL;
                lsp_handle_document_symbol(id, doc);
                free(uri);
            } else if (strcmp(method, "textDocument/signatureHelp") == 0) {
                char *uri = json_extract_string(msg, "uri");
                long line = json_extract_int(msg, "line", 0);
                long character = json_extract_int(msg, "character", 0);
                const char *doc = (uri != NULL) ? lsp_get_doc(&state, uri) : NULL;
                lsp_handle_signature_help(id, doc, line, character);
                free(uri);
            } else if (strcmp(method, "textDocument/formatting") == 0) {
                char *uri = json_extract_string(msg, "uri");
                const char *doc = (uri != NULL) ? lsp_get_doc(&state, uri) : NULL;
                lsp_handle_formatting(id, doc);
                free(uri);
            }
        }

        free(method);
        free(msg);
    }

    for (size_t i = 0; i < state.count; i++) {
        free(state.docs[i].uri);
        free(state.docs[i].text);
    }
    free(state.docs);
    return 0;
}
