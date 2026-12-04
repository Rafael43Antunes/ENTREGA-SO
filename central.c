#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <string.h>
#include <sys/stat.h> 
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>

#include "central.h"

Tarifador *ptr_tar_sinal = NULL;
char *ptr_pipe_sinal = NULL;


void encerra_tarifador(Tarifador *tar){
    printf("[Central] A encerrar o sistema e a desligar o tarifador...\n");

    close(tar->pipe_ct[1]);
    close(tar->pipe_tc[0]);
    waitpid(tar->pid, NULL, 0);

    if (ptr_pipe_sinal != NULL && unlink(ptr_pipe_sinal) == 0) {
        printf("[Central] Named pipe apagado.\n");
    }

    printf("[Central] Tarifador encerrado. Recursos libertados.\n");
}

void trata_sigint(int signum) {
    printf("\n[Sinal] Capturado o sinal SIGINT (Ctrl+C). A forcar encerramento...\n");
    
    if (ptr_tar_sinal != NULL) {
        encerra_tarifador(ptr_tar_sinal);
    }
    
    exit(EXIT_SUCCESS);
}

int tarifa(Tarifador *tar, const char *origem, const char *destino, float peso, float *distancia, float *valor) {
    char mensagem_envio[150];
    char resposta[100];

    snprintf(mensagem_envio, sizeof(mensagem_envio), "%s %s %.2f\n", origem, destino, peso);

    pthread_mutex_lock(&tar->mutex);

    if (write(tar->pipe_ct[1], mensagem_envio, strlen(mensagem_envio)) == -1) {
        perror("[Erro] Falha ao escrever no tarifador");
        pthread_mutex_unlock(&tar->mutex);
        return -1;
    }

    int lidos = read(tar->pipe_tc[0], resposta, sizeof(resposta) - 1);

    pthread_mutex_unlock(&tar->mutex);

    if (lidos <= 0) {
        fprintf(stderr, "[Erro] Sem resposta do tarifador.\n");
        return -1;
    }

    resposta[lidos] = '\0';
    if (sscanf(resposta, "%f %f", distancia, valor) != 2) {
        fprintf(stderr, "[Erro] Resposta invalida do tarifador: %s", resposta);
        return -1;
    }
    return 0;
}

void trata_pedido(Estado *estado, const char *corpo) {
    int id;
    char origem[32], destino[32];
    float peso, distancia, valor;

    if (sscanf(corpo, "%d %31s %31s %f", &id, origem, destino, &peso) != 4
        || strlen(origem) > 15 || strlen(destino) > 15 || peso <= 0) {
        fprintf(stderr, "[Aviso] Pedido invalido ignorado: %s\n", corpo);
        return;
    }

    // Tarifar FORA do mutex do estado (pode demorar)
    if (tarifa(estado->tar, origem, destino, peso, &distancia, &valor) == -1)
        return;

    pthread_mutex_lock(&estado->mutex);

    estado->total_recebidos++;

    int livre = -1;
    for (int i = 0; i < MAX_PEDIDOS; i++) {
        if (estado->pedidos[i].estado == LIVRE) {
            livre = i;
            break;
        }
    }

    if (livre == -1) {
        printf("\n[Admin] Tabela cheia: pedido %d descartado.\n", id);
    } else {
        estado->pedidos[livre].estado = POR_ATRIBUIR;
        estado->pedidos[livre].id = id;
        strcpy(estado->pedidos[livre].origem, origem);
        strcpy(estado->pedidos[livre].destino, destino);
        estado->pedidos[livre].peso = peso;
        estado->pedidos[livre].distancia = distancia;
        estado->pedidos[livre].valor = valor;
        //printf("\n[ADMIN] Pedido %d registado: %s -> %s (%.1f km, %.2f euros)\n", id, origem, destino, distancia, valor);
    }

    pthread_mutex_unlock(&estado->mutex);
}

int simula_pedido(Tarifador *tar, const char *origem, const char *destino, float peso) {
    float distancia, valor;

    if (tarifa(tar, origem, destino, peso, &distancia, &valor) == -1) {
        return -1;
    }
    printf("[Debug] Resultado da tarifa: %.1f km, %.2f euros\n", distancia, valor);
    return 0;
}

void inicia_tarifador(Tarifador *tar, const char *bindir){
    pthread_mutex_init(&tar->mutex, NULL);
    char caminho[256];
    int n = snprintf(caminho, sizeof(caminho), "%s/tarifador", bindir);
    if(n < 0 || n >= (int)sizeof(caminho)){
        fprintf(stderr, "[Erro] BINDIR demasiado longo.\n");
        unlink(ptr_pipe_sinal);
        exit(EXIT_FAILURE);
    }

    // Criar os pipes
    if(pipe(tar->pipe_ct) == -1){
        perror("[Erro] Falha ao criar o pipe_ct");
        unlink(ptr_pipe_sinal);
        exit(EXIT_FAILURE);
    }

    if(pipe(tar->pipe_tc) == -1){
       perror("[Erro] Falha ao criar o pipe_tc");
       close(tar->pipe_ct[0]);
       close(tar->pipe_ct[1]);
       unlink(ptr_pipe_sinal);
       exit(EXIT_FAILURE); 
    }

    tar->pid = fork();

    if(tar->pid == -1){
        perror("[Erro] Falha ao executar o fork");
        close(tar->pipe_ct[0]);
        close(tar->pipe_ct[1]);
        close(tar->pipe_tc[0]);
        close(tar->pipe_tc[1]);
        unlink(ptr_pipe_sinal);
        exit(EXIT_FAILURE);
    }

    //Se estivermos no filho (tarifador)
    if(tar->pid == 0){
        close(tar->pipe_ct[1]); //nao escreve no sentido central->tarifador
        close(tar->pipe_tc[0]); //nao le no sentido tarifador -> central

        dup2(tar->pipe_ct[0], STDIN_FILENO);

        dup2(tar->pipe_tc[1], STDOUT_FILENO);

        close(tar->pipe_ct[0]);
        close(tar->pipe_tc[1]);

        execl(caminho, "tarifador", NULL);

        perror("[Erro] Falha ao executar o tarifador");
        _exit(EXIT_FAILURE);
    }

    else{
        close(tar->pipe_ct[0]);
        close(tar->pipe_tc[1]);

        printf("[Central] Tarifador arrancou com PID %d.\n", tar->pid);


    }
}

void trata_registo(Estado *estado, const char *corpo) {
    int pid;
    char nome[50];

    if (sscanf(corpo, "%d %49s", &pid, nome) != 2) {
        fprintf(stderr, "[Aviso] Registo invalido ignorado: %s\n", corpo);
        return;
    }

    pthread_mutex_lock(&estado->mutex);

    int livre = -1;
    int ativos = 0;
    int repetido = 0;

    for (int i = 0; i < LIMITE_ESTAFETAS; i++) {
        if (!estado->estafetas[i].ativo) {
            if (livre == -1) livre = i;
            continue;
        }
        ativos++;
        if (strcmp(estado->estafetas[i].nome, nome) == 0) repetido = 1;
    }

    if (repetido) {
        printf("\n[Admin] Registo de '%s' recusado: nome ja em uso.\n", nome);
    } else if (ativos >= estado->max_estafetas) {
        printf("\n[Admin] Registo de '%s' recusado: central cheia.\n", nome);
    } else {
        estado->estafetas[livre].ativo = 1;
        estado->estafetas[livre].pid = pid;
        strcpy(estado->estafetas[livre].nome, nome);
        printf("\n[Admin] Estafeta '%s' registado (pid %d).\n", nome, pid);
    }

    pthread_mutex_unlock(&estado->mutex);
}

void *thread_le_pipe(void *arg) {
    Estado *estado = arg;
    int fd = estado->fd_pipe;
    char tipo[12];
    char corpo[51];

    while (read(fd, tipo, sizeof(tipo)) == sizeof(tipo)) {
        if (read(fd, corpo, 50) != 50) {   
            break;
        }
        tipo[sizeof(tipo) - 1] = '\0';
        corpo[50] = '\0';

        if (strcmp(tipo, "pedido") == 0) {
            trata_pedido(estado, corpo);
        } else if (strcmp(tipo, "RegistoEst") == 0) {
            trata_registo(estado, corpo);
        } else {
            printf("\n[Pipe] Mensagem desconhecida: %s\n", tipo);
        }
    }
    return NULL;
}

int main(int argc, char *argv[]){
    Tarifador tar;
    ConfigCentral config;

    printf("[Central] A iniciar sistema ...\n");
    
    // --- LEITURA DE PARÂMETROS ---

    // 1. Inicializar com os valores por omissão
    config.max_estafetas = DEFAULT_MAXESTAFETAS;
    config.prazo_aceita = DEFAULT_PRAZOACEITA;
    config.bindir = "."; // Diretoria atual por omissão
    config.central_pipe = NULL;

    config.total_pedidos = 0;
    config.total_concluidos = 0;
    config.valor_total = 0.0;

    
    // Obter variáveis de ambiente
    char *env_max = getenv("MAXESTAFETAS");
    if (env_max != NULL) {
        config.max_estafetas = atoi(env_max);
    }

    char *env_prazo = getenv("PRAZOACEITA");
    if (env_prazo != NULL) {
        config.prazo_aceita = atoi(env_prazo);
    }

    char *env_bindir = getenv("BINDIR");
    if (env_bindir != NULL) {
        config.bindir = env_bindir;
    }

    char *env_pipe = getenv("CENTRAL_PIPE");
    if (env_pipe != NULL){
        config.central_pipe = env_pipe;
    } else {
        fprintf(stderr, "[Erro] A variavel de ambiente CENTRAL_PIPE e obrigatoria.\n");
        exit(EXIT_FAILURE);
    }


    for (int i = 1; i < argc; i++){
        if(strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            config.max_estafetas = atoi(argv[i + 1]);
            i++;
        }
        else if(strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            config.prazo_aceita = atoi(argv[i + 1]);
            i++;
        } 
        else {
            fprintf(stderr, "Uso: %s [-m max_estafetas] [-p prazo_aceita]\n", argv[0]);
            exit(EXIT_FAILURE);
        }
    }

    if (config.max_estafetas < 1) {
        fprintf(stderr, "[Erro] MAXESTAFETAS tem de ser pelo menos 1.\n");
        exit(EXIT_FAILURE);
    }
    
    if (config.max_estafetas > LIMITE_ESTAFETAS) {
        config.max_estafetas = LIMITE_ESTAFETAS;
    }

    // Apenas para testar se tudo carregou bem
    printf("=== Parametros Carregados ===\n");
    printf("Max Estafetas: %d\n", config.max_estafetas);
    printf("Prazo Aceitacao: %d\n", config.prazo_aceita);
    printf("Diretoria Tarifador: %s\n", config.bindir);
    printf("Named Pipe Central: %s\n", config.central_pipe);
    printf("=============================\n");

    int fd_teste = open(config.central_pipe, O_WRONLY | O_NONBLOCK);
    if (fd_teste != -1) {
        close(fd_teste);
        fprintf(stderr, "[Erro] Ja existe uma central em execucao.\n");
        exit(EXIT_FAILURE);
    }

    unlink(config.central_pipe);
    if (mkfifo(config.central_pipe, 0600) == -1) {
        perror("[Erro] Falha ao criar o named pipe da central");
        exit(EXIT_FAILURE);
    }

    int fd_pipe = open(config.central_pipe, O_RDWR);
    if (fd_pipe == -1) {
        perror("[Erro] Falha ao abrir o named pipe da central");
        unlink(config.central_pipe);
        exit(EXIT_FAILURE);
    }

    ptr_pipe_sinal = config.central_pipe;
    printf("[Central] Named pipe '%s' criado.\n", config.central_pipe);

    inicia_tarifador(&tar, config.bindir);

    ptr_tar_sinal = &tar;
    signal(SIGINT, trata_sigint);

    signal(SIGPIPE, SIG_IGN);

    Estado estado = {0};              
    estado.tar = &tar;
    estado.fd_pipe = fd_pipe;
    estado.max_estafetas = config.max_estafetas;
    pthread_mutex_init(&estado.mutex, NULL);

    pthread_t t_pipe;
    if (pthread_create(&t_pipe, NULL, thread_le_pipe, &estado) != 0) {
        perror("[Erro] Falha ao criar a thread do pipe");
        encerra_tarifador(&tar);
        exit(EXIT_FAILURE);
    }


    char linha[256];
    char comando[50];

    printf("\nSistema pronto. Aguardando comandos...\n");

    while (1) {
        printf("central> ");
        
        if (fgets(linha, sizeof(linha), stdin) == NULL) {
            break;
        }

        if (sscanf(linha, "%49s", comando) != 1) {
            continue; // Se o utilizador apenas carregou no Enter, ignora
        }

        // --- VALIDAÇÃO DOS COMANDOS ---
        if (strcmp(comando, "encerra") == 0) {
            break; 
            
        } else if (strcmp(comando, "pedido") == 0) {
            char origem[50], destino[50];
            float peso;
            
            if (sscanf(linha, "pedido %49s %49s %f", origem, destino, &peso) == 3) {

                if (simula_pedido(&tar, origem, destino, peso) == -1) {
                    printf("[Erro] Tarifador indisponivel. A encerrar a central.\n");
                    break;
                }
            } else {
                printf("[Erro] Sintaxe incorreta. Uso: pedido <origem> <destino> <peso>\n");
            }
            
        } else if (strcmp(comando, "stats") == 0) {
            pthread_mutex_lock(&estado.mutex);
            int recebidos = estado.total_recebidos;
            pthread_mutex_unlock(&estado.mutex);

            printf("\n--- ESTATISTICAS ---\n");
            printf("Pedidos recebidos: %d\n", recebidos);
            printf("Pedidos atribuidos: 0\n");
            printf("Pedidos concluidos: %d\n", config.total_concluidos);
            printf("Pedidos expirados/perdidos: 0\n");
            printf("Valor total das entregas: %.2f euros\n", config.valor_total);
            printf("--------------------\n");
                    
        } else if(strcmp(comando, "pedidos") == 0){
            pthread_mutex_lock(&estado.mutex);

            printf("--- PEDIDOS ---\n");
            int n=0;
            for (int i=0; i < MAX_PEDIDOS; i++){
                Pedido *p = &estado.pedidos[i];
                if(p->estado == LIVRE)
                    continue;

                printf("%d: %s -> %s, %.1f kg, %.1f km, %.2f euros [%s]\n", p->id, p->origem, p->destino, p->peso, p->distancia, p->valor, p->estado == POR_ATRIBUIR ? "por atribuir" : "em curso");
                n++;
            }
            if (n == 0) printf("Sem pedidos.\n");
            printf("---------------\n");

            pthread_mutex_unlock(&estado.mutex);

        } else if (strcmp(comando, "estafetas") == 0) {
            pthread_mutex_lock(&estado.mutex);

            printf("--- ESTAFETAS ---\n");
            int n = 0;
            for (int i = 0; i < LIMITE_ESTAFETAS; i++) {
                if (!estado.estafetas[i].ativo) continue;
                printf("%s (pid %d)\n", estado.estafetas[i].nome, estado.estafetas[i].pid);
                n++;
            }
            if (n == 0) printf("Sem estafetas.\n");
            printf("-----------------\n");

            pthread_mutex_unlock(&estado.mutex);

        } else {
            printf("[Erro] Comando desconhecido.\n");
        }
    }
   
    encerra_tarifador(&tar);

    return 0;
}