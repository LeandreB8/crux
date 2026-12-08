#include "arena.h"
#include "ast.h"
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
        ok = sema_check_program(path, program);
    }

    if (ok) {
        printf("[crux] %s : OK (aucune erreur détectée)\n", path);
    }

    arena_free(&arena);
    free(source);
    return ok ? 0 : 1;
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

    printf("[crux] Commande '%s' sur '%s' (en cours d'implémentation - Phase 1).\n", cmd, path);
    return 0;
}
