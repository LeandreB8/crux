#include <stdio.h>
#include <string.h>

#define CRUX_VERSION "0.1.0-dev"

static void print_usage(void) {
    printf("Crux %s - Compilateur du langage Crux (.crx)\n\n", CRUX_VERSION);
    printf("Usage:\n");
    printf("  crux run <fichier.crx>     Compile et exécute un programme Crux\n");
    printf("  crux build <fichier.crx>   Compile un programme Crux en binaire natif\n");
    printf("  crux lex <fichier.crx>     Affiche les tokens du fichier (debug)\n");
    printf("  crux --version             Affiche la version de Crux\n");
}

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

    printf("[crux] Commande '%s' sur '%s' (pipeline en construction - Phase 1).\n", cmd, path);
    return 0;
}
