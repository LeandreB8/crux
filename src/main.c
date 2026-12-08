#include "arena.h"
#include "ast.h"
#include "codegen.h"
#include "lexer.h"
#include "parser.h"
#include "sema.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CRUX_VERSION "0.1.0-dev"

// Affiche l'aide et les commandes disponibles du compilateur crux.
static void print_usage(void) {
    printf("Crux %s - Compilateur du langage Crux (.crx)\n\n", CRUX_VERSION);
    printf("Usage:\n");
    printf("  crux run <fichier.crx>     Compile et exécute un programme Crux\n");
    printf("  crux build <fichier.crx>   Compile un programme Crux en binaire natif\n");
    printf("  crux check <fichier.crx>   Vérifie la syntaxe et les types sans compiler\n");
    printf("  crux emit-c <fichier.crx>  Affiche le code C11 généré (debug)\n");
    printf("  crux lex <fichier.crx>     Affiche les tokens du fichier (debug)\n");
    printf("  crux parse <fichier.crx>   Affiche l'AST du fichier (debug)\n");
    printf("  crux --version             Affiche la version de Crux\n");
}

// Lit un fichier entier en mémoire dans un buffer terminé par '\0'.
// L'appelant doit libérer le pointeur retourné avec free().
static char *read_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "Erreur: impossible d'ouvrir '%s'.\n", path);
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
        fprintf(stderr, "Erreur: mémoire insuffisante pour lire '%s'.\n", path);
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
            fprintf(stderr, "%s:%d:%d: erreur lexicale: %.*s\n",
                    path, tok.line, tok.col, (int)tok.length, tok.start);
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

// Exécute la commande `crux parse <fichier.crx>` et affiche l'AST généré.
static int run_parse_command(const char *path) {
    char *source = read_file(path);
    if (source == NULL) {
        return 1;
    }

    Arena arena;
    arena_init(&arena, 0);

    bool had_error = false;
    Program *program = parser_parse_source(path, source, &arena, &had_error);

    if (!had_error) {
        ast_print_program(program);
    }

    arena_free(&arena);
    free(source);
    return had_error ? 1 : 0;
}

// Exécute la commande `crux check <fichier.crx>` (Lexer + Parser + Type Checker).
static int run_check_command(const char *path) {
    char *source = read_file(path);
    if (source == NULL) {
        return 1;
    }

    Arena arena;
    arena_init(&arena, 0);

    bool had_error = false;
    Program *program = parser_parse_source(path, source, &arena, &had_error);

    bool ok = false;
    if (!had_error) {
        ok = sema_check_program(path, program, &arena);
    }

    if (ok) {
        printf("[crux] %s : OK (aucune erreur détectée)\n", path);
    }

    arena_free(&arena);
    free(source);
    return ok ? 0 : 1;
}

// Exécute la commande `crux emit-c <fichier.crx>` et imprime le C11 généré sur stdout.
static int run_emit_c_command(const char *path) {
    char *source = read_file(path);
    if (source == NULL) {
        return 1;
    }

    Arena arena;
    arena_init(&arena, 0);

    bool had_error = false;
    Program *program = parser_parse_source(path, source, &arena, &had_error);

    bool ok = false;
    if (!had_error && sema_check_program(path, program, &arena)) {
        ok = codegen_emit_c(program, stdout);
    }

    arena_free(&arena);
    free(source);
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

// Pipeline complet : Lexer -> Parser -> Sema -> Codegen C -> gcc.
// Si `run_after` vaut true, exécute le binaire puis supprime le binaire temporaire.
static int run_build_or_run_command(const char *path, bool run_after) {
    char *source = read_file(path);
    if (source == NULL) {
        return 1;
    }

    Arena arena;
    arena_init(&arena, 0);

    bool had_error = false;
    Program *program = parser_parse_source(path, source, &arena, &had_error);

    if (had_error || !sema_check_program(path, program, &arena)) {
        arena_free(&arena);
        free(source);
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
        fprintf(stderr, "Erreur: impossible de créer le fichier C temporaire '%s'.\n", c_path);
        arena_free(&arena);
        free(source);
        return 1;
    }

    codegen_emit_c(program, c_file);
    fclose(c_file);

    // Appelle gcc silencieusement pour produire le binaire natif optimisé
    char cmd[1280];
    snprintf(cmd, sizeof(cmd), "gcc -std=c11 -O2 -Wall -Wextra \"%s\" -o \"%s\"", c_path, bin_path);
    int gcc_status = system(cmd);
    remove(c_path);

    arena_free(&arena);
    free(source);

    if (gcc_status != 0) {
        fprintf(stderr, "Erreur: la compilation C par gcc a échoué.\n");
        return 1;
    }

    if (!run_after) {
        printf("[crux] Compilé avec succès -> %s\n", bin_path);
        return 0;
    }

    // Exécute le binaire compilé puis nettoie le fichier temporaire
    char run_cmd[600];
    snprintf(run_cmd, sizeof(run_cmd), "\"%s\"", bin_path);
    int run_status = system(run_cmd);
    remove(bin_path);
    return (run_status == 0) ? 0 : 1;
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

    if (argc < 3) {
        fprintf(stderr, "Erreur: fichier .crx manquant pour la commande '%s'.\n", argv[1]);
        return 1;
    }

    const char *cmd = argv[1];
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
    if (strcmp(cmd, "build") == 0) {
        return run_build_or_run_command(path, false);
    }
    if (strcmp(cmd, "run") == 0) {
        return run_build_or_run_command(path, true);
    }

    fprintf(stderr, "Erreur: commande inconnue '%s'. Lancez 'crux --help'.\n", cmd);
    return 1;
}
