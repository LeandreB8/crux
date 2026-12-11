#define _XOPEN_SOURCE 700

#include "arena.h"
#include "ast.h"
#include "codegen.h"
#include "diag.h"
#include "fmt.h"
#include "lexer.h"
#include "lsp.h"
#include "parser.h"
#include "sema.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CRUX_VERSION "0.7.0"

// Prints the CLI usage and available commands.
static void print_usage(void) {
    printf("Crux %s - Compiler for the Crux programming language (.crx)\n\n", CRUX_VERSION);
    printf("Usage:\n");
    printf("  crux run [--release] <file.crx>     Compile and execute a Crux program\n");
    printf("  crux build [--release] <file.crx>   Compile a Crux program into a native binary\n");
    printf("  crux check <file.crx>               Check syntax and types without compiling\n");
    printf("  crux emit-c <file.crx>              Print generated C11 code (debug)\n");
    printf("  crux lex <file.crx>                 Print tokens for a file (debug)\n");
    printf("  crux parse <file.crx>               Print AST for a file (debug)\n");
    printf("  crux fmt <file.crx>                 Format a Crux source file in place\n");
    printf("  crux lsp                            Start the Language Server (VS Code / IDE)\n");
    printf("  crux --version                      Show Crux compiler version\n");
}

// Lit un fichier entier en mémoire dans un buffer terminé par '\0'.
// L'appelant doit libérer le pointeur retourné avec free().
static char *read_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "error: cannot open '%s'\n", path);
        return NULL;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long size = ftell(file);
    if (size < 0) {
        fclose(file);
        return NULL;
    }
    rewind(file);

    char *buffer = (char *)malloc((size_t)size + 1);
    if (buffer == NULL) {
        fprintf(stderr, "error: out of memory while reading '%s'\n", path);
        fclose(file);
        return NULL;
    }

    size_t bytes_read = fread(buffer, 1, (size_t)size, file);
    buffer[bytes_read] = '\0';
    fclose(file);
    return buffer;
}

// Exécute la commande `crux lex <fichier.crx>` et affiche chaque token lu.
static int run_lex_command(const char *path) {
    char *source = read_file(path);
    if (source == NULL) {
        return 1;
    }

    Lexer lexer;
    lexer_init(&lexer, source);

    int errors = 0;
    for (;;) {
        Token tok = lexer_next_token(&lexer);

        if (tok.kind == TOKEN_ERROR) {
            char msg[256];
            snprintf(msg, sizeof(msg), "%.*s", (int)tok.length, tok.start);
            diag_report(DIAG_ERROR, path, tok.line, tok.col, 1, msg, NULL);
            errors++;
            continue;
        }

        if (tok.kind == TOKEN_NEWLINE) {
            printf("%4d:%-3d %-12s \\n\n", tok.line, tok.col, token_kind_name(tok.kind));
        } else if (tok.kind == TOKEN_EOF) {
            printf("%4d:%-3d %-12s\n", tok.line, tok.col, token_kind_name(tok.kind));
            break;
        } else {
            printf("%4d:%-3d %-12s %.*s\n",
                   tok.line, tok.col, token_kind_name(tok.kind),
                   (int)tok.length, tok.start);
        }
    }

    free(source);
    return errors > 0 ? 1 : 0;
}

// =========================================================================
// Chargeur multi-fichiers (`import "foo.crx"` / `import foo`) avec déduplication
// =========================================================================

typedef struct {
    Arena *arena;
    char **loaded_paths;
    size_t loaded_count;
    char **sources;
    size_t source_count;
    EnumDecl **enums;
    size_t enum_count;
    MixinDecl **mixins;
    size_t mixin_count;
    TypeDecl **types;
    size_t type_count;
    ExtendDecl **extends;
    size_t extend_count;
    OpDecl **ops;
    size_t op_count;
    bool had_error;
} ModuleLoader;

// Vérifie si un chemin canonique a déjà été chargé (évite doublons et cycles d'import).
static bool loader_already_loaded(const ModuleLoader *ml, const char *canon_path) {
    for (size_t i = 0; i < ml->loaded_count; i++) {
        if (strcmp(ml->loaded_paths[i], canon_path) == 0) {
            return true;
        }
    }
    return false;
}

// Résout le chemin d'un module de la bibliothèque standard (`std/<subpath>`).
// Ordre de recherche : $CRUX_STD_PATH, puis <dossier_de_crux>/std, puis ./std.
static bool resolve_std_module_path(const char *subpath, char *out, size_t out_cap) {
    // 1. Variable d'environnement CRUX_STD_PATH
    const char *env_std = getenv("CRUX_STD_PATH");
    if (env_std != NULL && env_std[0] != '\0') {
        snprintf(out, out_cap, "%s/%s", env_std, subpath);
        if (access(out, R_OK) == 0) {
            return true;
        }
    }

    // 2. Dossier `std/` à côté de l'exécutable `crux`
    char exe_path[PATH_MAX];
    ssize_t exe_len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (exe_len > 0) {
        exe_path[exe_len] = '\0';
        char *slash = strrchr(exe_path, '/');
        if (slash != NULL) {
            *slash = '\0';
            snprintf(out, out_cap, "%s/std/%s", exe_path, subpath);
            if (access(out, R_OK) == 0) {
                return true;
            }
        }
    }

    // 3. Fallback dans le répertoire courant `./std/`
    snprintf(out, out_cap, "std/%s", subpath);
    if (access(out, R_OK) == 0) {
        return true;
    }
    return false;
}

// Charge un fichier `.crx` et tous ses `import` récursivement.
static void loader_load_file(ModuleLoader *ml, const char *path) {
    char *canon = realpath(path, NULL);
    if (canon == NULL) {
        fprintf(stderr, "error: module not found '%s'\n", path);
        ml->had_error = true;
        return;
    }
    if (loader_already_loaded(ml, canon)) {
        free(canon);
        return;
    }

    ml->loaded_paths = (char **)realloc(ml->loaded_paths, (ml->loaded_count + 1) * sizeof(char *));
    ml->loaded_paths[ml->loaded_count++] = canon;

    char *source = read_file(canon);
    if (source == NULL) {
        ml->had_error = true;
        return;
    }
    ml->sources = (char **)realloc(ml->sources, (ml->source_count + 1) * sizeof(char *));
    ml->sources[ml->source_count++] = source;

    bool parse_err = false;
    Program *mod = parser_parse_source(path, source, ml->arena, &parse_err);
    if (parse_err) {
        ml->had_error = true;
        return;
    }

    // Extraire le dossier du fichier courant pour résoudre les imports relatifs
    const char *last_slash = strrchr(canon, '/');
    size_t dir_len = (last_slash != NULL) ? (size_t)(last_slash - canon) : 0;

    for (size_t i = 0; i < mod->import_count; i++) {
        ImportDecl imp = mod->imports[i];
        char rel[512];
        if (imp.is_string && imp.path.length >= 2) {
            snprintf(rel, sizeof(rel), "%.*s", (int)(imp.path.length - 2), imp.path.start + 1);
        } else {
            snprintf(rel, sizeof(rel), "%.*s.crx", (int)imp.path.length, imp.path.start);
        }
        char full[1024];
        if (!imp.is_string && strncmp(rel, "std/", 4) == 0) {
            if (!resolve_std_module_path(rel + 4, full, sizeof(full))) {
                fprintf(stderr, "error: standard module not found 'std/%.*s'\n",
                        (int)(imp.path.length > 4 ? imp.path.length - 4 : imp.path.length),
                        imp.path.length > 4 ? imp.path.start + 4 : imp.path.start);
                ml->had_error = true;
                continue;
            }
        } else if (rel[0] == '/' || dir_len == 0) {
            snprintf(full, sizeof(full), "%s", rel);
        } else {
            snprintf(full, sizeof(full), "%.*s/%s", (int)dir_len, canon, rel);
        }
        loader_load_file(ml, full);
    }

    // Fusionne toutes les déclarations du module dans le programme unifié
    if (mod->enum_count > 0) {
        ml->enums = (EnumDecl **)realloc(ml->enums, (ml->enum_count + mod->enum_count) * sizeof(EnumDecl *));
        memcpy(ml->enums + ml->enum_count, mod->enums, mod->enum_count * sizeof(EnumDecl *));
        ml->enum_count += mod->enum_count;
    }
    if (mod->mixin_count > 0) {
        ml->mixins = (MixinDecl **)realloc(ml->mixins, (ml->mixin_count + mod->mixin_count) * sizeof(MixinDecl *));
        memcpy(ml->mixins + ml->mixin_count, mod->mixins, mod->mixin_count * sizeof(MixinDecl *));
        ml->mixin_count += mod->mixin_count;
    }
    if (mod->type_count > 0) {
        ml->types = (TypeDecl **)realloc(ml->types, (ml->type_count + mod->type_count) * sizeof(TypeDecl *));
        memcpy(ml->types + ml->type_count, mod->types, mod->type_count * sizeof(TypeDecl *));
        ml->type_count += mod->type_count;
    }
    if (mod->extend_count > 0) {
        ml->extends = (ExtendDecl **)realloc(ml->extends, (ml->extend_count + mod->extend_count) * sizeof(ExtendDecl *));
        memcpy(ml->extends + ml->extend_count, mod->extends, mod->extend_count * sizeof(ExtendDecl *));
        ml->extend_count += mod->extend_count;
    }
    if (mod->op_count > 0) {
        ml->ops = (OpDecl **)realloc(ml->ops, (ml->op_count + mod->op_count) * sizeof(OpDecl *));
        memcpy(ml->ops + ml->op_count, mod->ops, mod->op_count * sizeof(OpDecl *));
        ml->op_count += mod->op_count;
    }
}

// Charge un fichier Crux et tous ses imports dans un Program unifié.
static Program *load_program_with_imports(const char *path, Arena *arena,
                                          char ***out_sources, size_t *out_src_count,
                                          bool *had_error) {
    ModuleLoader ml;
    memset(&ml, 0, sizeof(ModuleLoader));
    ml.arena = arena;

    loader_load_file(&ml, path);

    Program *prog = (Program *)arena_alloc(arena, sizeof(Program));
    prog->enum_count = ml.enum_count;
    if (ml.enum_count > 0) {
        prog->enums = (EnumDecl **)arena_alloc(arena, ml.enum_count * sizeof(EnumDecl *));
        memcpy(prog->enums, ml.enums, ml.enum_count * sizeof(EnumDecl *));
    }
    prog->mixin_count = ml.mixin_count;
    if (ml.mixin_count > 0) {
        prog->mixins = (MixinDecl **)arena_alloc(arena, ml.mixin_count * sizeof(MixinDecl *));
        memcpy(prog->mixins, ml.mixins, ml.mixin_count * sizeof(MixinDecl *));
    }
    prog->type_count = ml.type_count;
    if (ml.type_count > 0) {
        prog->types = (TypeDecl **)arena_alloc(arena, ml.type_count * sizeof(TypeDecl *));
        memcpy(prog->types, ml.types, ml.type_count * sizeof(TypeDecl *));
    }
    prog->extend_count = ml.extend_count;
    if (ml.extend_count > 0) {
        prog->extends = (ExtendDecl **)arena_alloc(arena, ml.extend_count * sizeof(ExtendDecl *));
        memcpy(prog->extends, ml.extends, ml.extend_count * sizeof(ExtendDecl *));
    }
    prog->op_count = ml.op_count;
    if (ml.op_count > 0) {
        prog->ops = (OpDecl **)arena_alloc(arena, ml.op_count * sizeof(OpDecl *));
        memcpy(prog->ops, ml.ops, ml.op_count * sizeof(OpDecl *));
    }

    for (size_t i = 0; i < ml.loaded_count; i++) {
        free(ml.loaded_paths[i]);
    }
    free(ml.loaded_paths);
    free(ml.enums);
    free(ml.mixins);
    free(ml.types);
    free(ml.extends);
    free(ml.ops);

    *out_sources = ml.sources;
    *out_src_count = ml.source_count;
    *had_error = ml.had_error;
    return prog;
}

// Libère tous les buffers sources alloués par `load_program_with_imports`.
static void free_loaded_sources(char **sources, size_t count) {
    for (size_t i = 0; i < count; i++) {
        free(sources[i]);
    }
    free(sources);
}

// Exécute la commande `crux parse <fichier.crx>` et affiche l'AST généré.
static int run_parse_command(const char *path) {
    Arena arena;
    arena_init(&arena, 0);

    char **sources = NULL;
    size_t src_count = 0;
    bool had_error = false;
    Program *program = load_program_with_imports(path, &arena, &sources, &src_count, &had_error);

    if (!had_error) {
        ast_print_program(program);
    }

    arena_free(&arena);
    free_loaded_sources(sources, src_count);
    return had_error ? 1 : 0;
}

// Exécute la commande `crux check <fichier.crx>` (Lexer + Parser + Type Checker).
static int run_check_command(const char *path) {
    Arena arena;
    arena_init(&arena, 0);

    char **sources = NULL;
    size_t src_count = 0;
    bool had_error = false;
    Program *program = load_program_with_imports(path, &arena, &sources, &src_count, &had_error);

    bool ok = false;
    if (!had_error) {
        ok = sema_check_program(path, program, &arena);
    }

    if (ok) {
        printf("[crux] %s: OK (no errors)\n", path);
    }

    arena_free(&arena);
    free_loaded_sources(sources, src_count);
    return ok ? 0 : 1;
}

// Exécute la commande `crux emit-c <fichier.crx>` et imprime le C11 généré sur stdout.
static int run_emit_c_command(const char *path) {
    Arena arena;
    arena_init(&arena, 0);

    char **sources = NULL;
    size_t src_count = 0;
    bool had_error = false;
    Program *program = load_program_with_imports(path, &arena, &sources, &src_count, &had_error);

    bool ok = false;
    if (!had_error && sema_check_program(path, program, &arena)) {
        ok = codegen_emit_c(program, stdout);
    }

    arena_free(&arena);
    free_loaded_sources(sources, src_count);
    return ok ? 0 : 1;
}

// Calcule le nom du binaire de sortie en retirant l'extension `.crx` si présente.
static void make_output_binary_path(const char *crx_path, char *out_buf, size_t out_size) {
    size_t len = strlen(crx_path);
    if (len > 4 && strcmp(crx_path + len - 4, ".crx") == 0) {
        snprintf(out_buf, out_size, "%.*s", (int)(len - 4), crx_path);
    } else {
        snprintf(out_buf, out_size, "%s.out", crx_path);
    }
}

// Pipeline complet : Lexer -> Parser (+ imports) -> Sema -> Codegen C -> gcc.
// Si `run_after` vaut true, exécute le binaire puis supprime le binaire temporaire.
// Si `release` vaut true, active `-O3 -march=native -flto -DNDEBUG`.
// `extra_argv` permet de passer des options linker C (ex: -lm, -lsqlite3, lib.o).
static int run_build_or_run_command(const char *path, bool run_after, bool release,
                                    int extra_argc, char **extra_argv) {
    Arena arena;
    arena_init(&arena, 0);

    char **sources = NULL;
    size_t src_count = 0;
    bool had_error = false;
    Program *program = load_program_with_imports(path, &arena, &sources, &src_count, &had_error);

    if (had_error || !sema_check_program(path, program, &arena)) {
        arena_free(&arena);
        free_loaded_sources(sources, src_count);
        return 1;
    }

    char c_path[512];
    char bin_path[512];
    if (run_after) {
        snprintf(c_path, sizeof(c_path), "/tmp/crux_run_tmp.c");
        snprintf(bin_path, sizeof(bin_path), "/tmp/crux_run_tmp_bin");
    } else {
        snprintf(c_path, sizeof(c_path), "%s.c", path);
        make_output_binary_path(path, bin_path, sizeof(bin_path));
    }

    FILE *c_file = fopen(c_path, "wb");
    if (c_file == NULL) {
        fprintf(stderr, "error: cannot create temporary C file '%s'\n", c_path);
        arena_free(&arena);
        free_loaded_sources(sources, src_count);
        return 1;
    }

    codegen_emit_c(program, c_file);
    fclose(c_file);

    // Appelle gcc silencieusement pour produire le binaire natif optimisé
    const char *opt_flags = release
        ? "-O3 -march=native -flto -DNDEBUG"
        : "-O2";
    char cmd[2048];
    int pos = snprintf(cmd, sizeof(cmd), "gcc -std=c11 %s -Wall -Wextra \"%s\" -o \"%s\"",
                       opt_flags, c_path, bin_path);
    for (int i = 0; i < extra_argc && pos > 0 && (size_t)pos < sizeof(cmd) - 2; i++) {
        if (strcmp(extra_argv[i], "--release") == 0) {
            continue;
        }
        pos += snprintf(cmd + pos, sizeof(cmd) - (size_t)pos, " \"%s\"", extra_argv[i]);
    }
    if (pos > 0 && (size_t)pos < sizeof(cmd) - 5) {
        pos += snprintf(cmd + pos, sizeof(cmd) - (size_t)pos, " -lm");
    }
    int gcc_status = system(cmd);
    remove(c_path);

    arena_free(&arena);
    free_loaded_sources(sources, src_count);

    if (gcc_status != 0) {
        fprintf(stderr, "error: C compilation via gcc failed\n");
        return 1;
    }

    if (!run_after) {
        printf("[crux] Built successfully -> %s\n", bin_path);
        return 0;
    }

    // Exécute le binaire compilé puis nettoie le fichier temporaire
    char run_cmd[600];
    snprintf(run_cmd, sizeof(run_cmd), "\"%s\"", bin_path);
    int run_status = system(run_cmd);
    remove(bin_path);
    return (run_status == 0) ? 0 : 1;
}

// Formate un fichier `.crx` en place avec `crux fmt <fichier.crx>`.
static int run_fmt_command(const char *path) {
    char *source = read_file(path);
    if (source == NULL) {
        return 1;
    }
    char *formatted = crux_format_source(source);
    free(source);
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        fprintf(stderr, "error: cannot write to '%s'\n", path);
        free(formatted);
        return 1;
    }
    fwrite(formatted, 1, strlen(formatted), f);
    fclose(f);
    free(formatted);
    printf("[crux] Formatted %s\n", path);
    return 0;
}

// Point d'entrée principal du CLI `crux`.
int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0) {
        printf("crux %s\n", CRUX_VERSION);
        return 0;
    }

    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        print_usage();
        return 0;
    }

    if (strcmp(argv[1], "lsp") == 0) {
        return lsp_run_server();
    }

    const char *cmd = argv[1];
    bool is_known_cmd =
        strcmp(cmd, "lex") == 0 ||
        strcmp(cmd, "parse") == 0 ||
        strcmp(cmd, "check") == 0 ||
        strcmp(cmd, "emit-c") == 0 ||
        strcmp(cmd, "fmt") == 0 ||
        strcmp(cmd, "build") == 0 ||
        strcmp(cmd, "run") == 0;

    if (!is_known_cmd) {
        fprintf(stderr, "error: unknown command '%s'\n", cmd);
        size_t clen = strlen(cmd);
        if (clen >= 4 && strcmp(cmd + clen - 4, ".crx") == 0) {
            fprintf(stderr, "  = help: did you mean 'crux run %s' or 'crux build %s'?\n", cmd, cmd);
        } else {
            fprintf(stderr, "  = help: run 'crux --help' to see available commands\n");
        }
        return 1;
    }

    if (argc < 3) {
        fprintf(stderr, "error: missing .crx file for command '%s'\n", cmd);
        fprintf(stderr, "  = help: usage: crux %s <file.crx>\n", cmd);
        return 1;
    }

    diag_reset();
    const char *path = argv[2];

    if (strcmp(cmd, "lex") == 0) {
        return run_lex_command(path);
    }
    if (strcmp(cmd, "parse") == 0) {
        return run_parse_command(path);
    }
    if (strcmp(cmd, "check") == 0) {
        return run_check_command(path);
    }
    if (strcmp(cmd, "emit-c") == 0) {
        return run_emit_c_command(path);
    }
    if (strcmp(cmd, "fmt") == 0) {
        return run_fmt_command(path);
    }
    if (strcmp(cmd, "build") == 0 || strcmp(cmd, "run") == 0) {
        bool run_after = (strcmp(cmd, "run") == 0);
        bool release = false;
        const char *target_path = NULL;
        int extra_start = 3;
        if (strcmp(path, "--release") == 0) {
            release = true;
            if (argc < 4) {
                fprintf(stderr, "error: missing .crx file after '--release'\n");
                return 1;
            }
            target_path = argv[3];
            extra_start = 4;
        } else {
            target_path = path;
            for (int i = 3; i < argc; i++) {
                if (strcmp(argv[i], "--release") == 0) {
                    release = true;
                }
            }
        }
        return run_build_or_run_command(target_path, run_after, release,
                                        argc - extra_start, argv + extra_start);
    }

    return 1;
}
