#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/select.h>

#include "central.h"

volatile sig_atomic_t terminar = 0;

void trata_sigint (int signum) {
    (void)signum;
    terminar = 1;
}

int envia(int fd, const char *tipo, const char *corpo) {
    Mensagem m = {0};

    strncpy(m.tipo, tipo, sizeof(m.tipo) - 1);
    strncpy(m.corpo, corpo, sizeof(m.corpo) - 1);

    if (write(fd, &m, sizeof(m)) != sizeof(m)) {
        return -1;
    }
    return 0;
}

int trata_mensagem(int fd_in) {
    MsgCentral m;

    if (read(fd_in, &m, sizeof(m)) != sizeof(m)) {
        printf("\n[Estafeta] A central deixou de responder.\n");
        return -1;
    }
    m.tipo[sizeof(m.tipo) - 1] = '\0';
    m.corpo[sizeof(m.corpo) - 1] = '\0';
    printf("\n%s\n", m.corpo);

    if (strcmp(m.tipo, "recusa") == 0 || strcmp(m.tipo, "encerra") == 0) {
        return -1;
    }
    return 0;
}

// Le um comando do teclado e envia-o a central. Devolve -1 se o estafeta deve terminar.
int trata_comando(int fd_out) {
    char linha[256];
    char cmd[20];
    char arg[50] = "";

    ssize_t n = read(STDIN_FILENO, linha, sizeof(linha) - 1);
    if (n <= 0) {                           // Ctrl+D
        envia(fd_out, "sai", "");
        return -1;
    }
    linha[n] = '\0';

    if (sscanf(linha, "%19s %49s", cmd, arg) < 1) {
        return 0;                           // linha vazia
    }

    if (envia(fd_out, cmd, arg) == -1) {
        printf("\n[Estafeta] A central deixou de responder.\n");
        return -1;
    }
    if (strcmp(cmd, "sai") == 0) {
        return -1;
    }
    return 0;
}



int main(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "Uso: %s <nome>\n", argv[0]);
        return EXIT_FAILURE;
    }

    char *nome = argv[1];
    if (strlen(nome) == 0 || strlen(nome) > 20 || strchr(nome, ' ') != NULL) {
        fprintf(stderr, "[Erro] Nome invalido (1-20 caracteres, sem espacos).\n");
        return EXIT_FAILURE;
    }

    char *pipe_central = getenv("CENTRAL_PIPE");
    if (pipe_central == NULL) {
        fprintf(stderr, "[Erro] A variavel de ambiente CENTRAL_PIPE e obrigatoria.\n");
        return EXIT_FAILURE;
    }

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    sa.sa_handler = trata_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;                
    sigaction(SIGINT, &sa, NULL);

    // Criar os dois FIFOs privado
    char pipe_in[64], pipe_out[64];
    snprintf(pipe_in,  sizeof(pipe_in),  "/tmp/estafeta_%d_in",  getpid());
    snprintf(pipe_out, sizeof(pipe_out), "/tmp/estafeta_%d_out", getpid());

    if (mkfifo(pipe_in, 0600) == -1) {
        perror("[Erro] mkfifo");
        return EXIT_FAILURE;
    }
    if (mkfifo(pipe_out, 0600) == -1) {
        perror("[Erro] mkfifo");
        unlink(pipe_in);
        return EXIT_FAILURE;
    }

    //Registar na centrak ~
    int fd_central = open(pipe_central, O_WRONLY | O_NONBLOCK);
    if (fd_central == -1) {
        fprintf(stderr, "[Erro] A central nao esta a correr.\n");
        unlink(pipe_in);
        unlink(pipe_out);
        return EXIT_FAILURE;
    }

    char corpo_reg[50];
    snprintf(corpo_reg, sizeof(corpo_reg), "%d %s", getpid(), nome);

    if (envia(fd_central, "RegistoEst", corpo_reg) == -1) {
        perror("[Erro] Falha ao enviar o registo");
        close(fd_central);
        unlink(pipe_in);
        unlink(pipe_out);
        return EXIT_FAILURE;
    }
    close(fd_central);

    //Abrir os FIFOs privados
    printf("[Estafeta] A aguardar a central...\n");
    int fd_out = open(pipe_out, O_WRONLY);
    if (fd_out == -1) {
        if (errno != EINTR) perror("[Erro] open");
        unlink(pipe_in);
        unlink(pipe_out);
        return EXIT_FAILURE;
    }

    int fd_in = open(pipe_in, O_RDONLY);
    if (fd_in == -1) {
        if (errno != EINTR) perror("[Erro] open");
        close(fd_out);
        unlink(pipe_in);
        unlink(pipe_out);
        return EXIT_FAILURE;
    }

    //Ciclo principal
    char linha[256];
    fd_set conj;
    int maxfd = fd_in + 1;

    while (!terminar) {
        printf("%s> ", nome);
        fflush(stdout);

        FD_ZERO(&conj);
        FD_SET(STDIN_FILENO, &conj);
        FD_SET(fd_in, &conj);

        if (select(maxfd, &conj, NULL, NULL, NULL) == -1) {
            if (errno == EINTR) continue;
            perror("[Erro] select");
            break;
        }

        if (FD_ISSET(fd_in, &conj) && trata_mensagem(fd_in) == -1) break;
        if (FD_ISSET(STDIN_FILENO, &conj) && trata_comando(fd_out) == -1) break;
    }

    // 7. Limpeza
    if (terminar) {
        envia(fd_out, "sai", "");             
    }

    close(fd_in);
    close(fd_out);

    unlink(pipe_in);
    unlink(pipe_out);

    printf("[Estafeta] Terminado.\n");
    return EXIT_SUCCESS;

}