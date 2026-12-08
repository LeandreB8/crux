#define _XOPEN_SOURCE 700

#include "lsp.h"
#include "arena.h"
#include "ast.h"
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
// Tampon dynamique pour construire les réponses JSON proprement
// =========================================================================

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

// Ajoute `n` octets à un StrBuf.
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

// Ajoute une chaîne C terminée par '\0' à un StrBuf.
static void sb_append(StrBuf *sb, const char *s) {
    sb_append_n(sb, s, strlen(s));
}

// Ajoute une chaîne échappée JSON (sans les guillemets externes) à un StrBuf.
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

// Libère un StrBuf.
static void sb_free(StrBuf *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

// =========================================================================
// Transport LSP (en-têtes Content-Length sur stdin/stdout)
// =========================================================================

// Lit un message JSON-RPC complet depuis stdin (NULL sur EOF).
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

// Envoie un message JSON-RPC complet sur stdout avec son en-tête Content-Length.
static void lsp_send_message(const char *json) {
    size_t len = strlen(json);
    fprintf(stdout, "Content-Length: %zu\r\n\r\n%s", len, json);
    fflush(stdout);
}

// =========================================================================
// Mini extracteurs JSON (pour method, id, uri, text, line, character)
// =========================================================================

// Extrait et dé-échappe la valeur chaîne associée à `"key": "..."` dans `json`.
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

// Extrait un entier associé à `"key": 123` dans `json` (renvoie `fallback` si absent).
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
// Stockage des documents ouverts en mémoire
// =========================================================================

typedef struct {
    char *uri;
    char *text;
} OpenDoc;

typedef struct {
    OpenDoc *docs;
    size_t count;
} LspState;

// Met à jour ou ajoute un document ouvert dans l'état du serveur.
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

// Recherche le texte courant d'un document par son URI.
static const char *lsp_get_doc(const LspState *st, const char *uri) {
    for (size_t i = 0; i < st->count; i++) {
        if (strcmp(st->docs[i].uri, uri) == 0) {
            return st->docs[i].text;
        }
    }
    return NULL;
}

// =========================================================================
// Diagnostics temps réel via notre vrai Lexer -> Parser -> Sema
// =========================================================================

// Analyse `source` en capturant stderr, puis publie `textDocument/publishDiagnostics`.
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
    bool had_error = false;
    Program *prog = parser_parse_source("buffer.crx", source, &arena, &had_error);
    if (!had_error) {
        sema_check_program("buffer.crx", prog, &arena);
    }
    arena_free(&arena);

    fflush(stderr);
    dup2(saved_stderr, STDERR_FILENO);
    close(saved_stderr);

    // Lire tout ce que Parser/Sema a écrit sur stderr
    StrBuf err_buf = {0};
    char tmp[512];
    ssize_t nread;
    while ((nread = read(pipefd[0], tmp, sizeof(tmp))) > 0) {
        sb_append_n(&err_buf, tmp, (size_t)nread);
    }
    close(pipefd[0]);

    // Construire la notification LSP `textDocument/publishDiagnostics`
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
            // Format attendu : `buffer.crx:<line>:<col>: <message>`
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

                char head[256];
                snprintf(head, sizeof(head),
                         "{\"range\":{\"start\":{\"line\":%ld,\"character\":%ld},"
                         "\"end\":{\"line\":%ld,\"character\":%ld}},"
                         "\"severity\":1,\"source\":\"crux\",\"message\":\"",
                         line - 1, col - 1, line - 1, col + 1);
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
// Autocomplétion contextuelle (`textDocument/completion`)
// =========================================================================

// Ajoute un élément de complétion JSON dans `sb`.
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

// Extrait l'identifiant juste avant un `.` à la position `(target_line, target_col)` (0-indexés).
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
    // Recule sur le préfixe éventuel en cours de frappe après le '.'
    const char *q = p;
    while (q > line_start && (isalnum((unsigned char)q[-1]) || q[-1] == '_')) q--;
    if (q <= line_start || q[-1] != '.') {
        return false;
    }
    q--; // avant le '.'
    const char *id_end = q;
    while (q > line_start && (isalnum((unsigned char)q[-1]) || q[-1] == '_')) q--;
    size_t len = (size_t)(id_end - q);
    if (len == 0 || len >= out_sz) return false;
    memcpy(out_ident, q, len);
    out_ident[len] = '\0';
    return true;
}

// Répond à `textDocument/completion` en proposant types, mots-clés, symboles et membres.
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
        // Parse silencieusement (stderr redirigé vers /dev/null)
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
                // Est-ce un nom d'enum ? -> proposer ses variantes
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
                // Est-ce un nom de type ? -> proposer membres static + introspection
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
                                add_comp_item(&resp, &first, mn.start, mn.length, 2, "méthode static");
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
                // Propriétés et méthodes communes (String, collections, types du fichier)
                add_comp_item(&resp, &first, "len", 3, 10, "u64 (String / collection)");
                add_comp_item(&resp, &first, "cstr", 4, 10, "*u8 (String C zéro copie)");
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
                                add_comp_item(&resp, &first, mn.start, mn.length, 2, "méthode");
                            }
                        }
                    }
                }
            }
        }
    } else {
        // Complétion générale : types primitifs, collections, mots-clés, built-ins et symboles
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
            add_comp_item(&resp, &first, KWS[i], strlen(KWS[i]), 14, "mot-clé");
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

// Extrait l'identifiant sous le curseur `(target_line, target_col)`.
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
    if (len == 0 || len >= out_sz) return false;
    memcpy(out, s, len);
    out[len] = '\0';
    return true;
}

// Répond à `textDocument/hover` avec la documentation du symbole survolé.
static void lsp_handle_hover(long id, const char *source, long line, long col) {
    char word[128];
    if (source == NULL || !get_word_at(source, line, col, word, sizeof(word))) {
        char null_resp[96];
        snprintf(null_resp, sizeof(null_resp), "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":null}", id);
        lsp_send_message(null_resp);
        return;
    }

    char info[256] = {0};
    if (strcmp(word, "print") == 0) snprintf(info, sizeof(info), "op void print(String s)");
    else if (strcmp(word, "input") == 0) snprintf(info, sizeof(info), "op !String input()");
    else if (strcmp(word, "error") == 0) snprintf(info, sizeof(info), "op Error error(String msg)");
    else if (strcmp(word, "fs") == 0) snprintf(info, sizeof(info), "module fs { read, write, exists }");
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

        for (size_t i = 0; info[0] == '\0' && i < prog->op_count; i++) {
            Token on = prog->ops[i]->name;
            if (strlen(word) == on.length && memcmp(word, on.start, on.length) == 0) {
                snprintf(info, sizeof(info), "%sop %.*s(%zu param(s))",
                         prog->ops[i]->is_extern ? "extern \"C\" " : "",
                         (int)on.length, on.start, prog->ops[i]->param_count);
            }
        }
        for (size_t i = 0; info[0] == '\0' && i < prog->type_count; i++) {
            Token tn = prog->types[i]->name;
            if (strlen(word) == tn.length && memcmp(word, tn.start, tn.length) == 0) {
                snprintf(info, sizeof(info), "type %.*s (%zu attributs, %zu méthodes)",
                         (int)tn.length, tn.start,
                         prog->types[i]->field_count, prog->types[i]->method_count);
            }
        }
        for (size_t i = 0; info[0] == '\0' && i < prog->enum_count; i++) {
            Token en = prog->enums[i]->name;
            if (strlen(word) == en.length && memcmp(word, en.start, en.length) == 0) {
                snprintf(info, sizeof(info), "enum %.*s (%zu variantes)",
                         (int)en.length, en.start, prog->enums[i]->variant_count);
            }
        }
        arena_free(&arena);
    }

    if (info[0] == '\0') {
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
    sb_append_json_escaped(&resp, info, strlen(info));
    sb_append(&resp, "\\n```\"}}}");
    lsp_send_message(resp.data);
    sb_free(&resp);
}

// =========================================================================
// Boucle principale du serveur LSP (`crux lsp`)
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
                         "\"hoverProvider\":true}}}",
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
