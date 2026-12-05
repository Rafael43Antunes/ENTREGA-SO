#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <string.h>
#include <sys/stat.h> 
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>
#include <time.h>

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

typedef struct {
    Estado *estado;
    int indice;          
    pid_t pid;
    char nome[50];
    char motivo[100];    
} ArgEstafeta;

int responde(int fd, const char *tipo, const char *corpo) {
    MsgCentral m = {0};

    strncpy(m.tipo, tipo, sizeof(m.tipo) - 1);
    strncpy(m.corpo, corpo, sizeof(m.corpo) - 1);

    if (write(fd, &m, sizeof(m)) != sizeof(m)) {
        return -1;
    }
    return 0;
}

void anuncia(Estado *estado, const char *texto) {
    for (int i = 0; i < LIMITE_ESTAFETAS; i++) {
        Estafeta *e = &estado->estafetas[i];
        if (e->ativo && e->fd_escreve != -1) {
            responde(e->fd_escreve, "texto", texto);
        }
    }
}

void formata_anuncio(const Pedido *p, char *texto, size_t tam) {
    snprintf(texto, tam, "Novo pedido %d: %s -> %s, %.1f kg, %.1f km, %.2f euros", p->id, p->origem, p->destino, p->peso, p->distancia, p->valor);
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

        estado->pedidos[livre].estafeta = -1;
        estado->pedidos[livre].ja_atribuido = 0;
        estado->pedidos[livre].limite = time(NULL) + estado->prazo_aceita;
        estado->pedidos[livre].restante = 0;
        //printf("\n[ADMIN] Pedido %d registado: %s -> %s (%.1f km, %.2f euros)\n", id, origem, destino, distancia, valor);

        char texto[200];
        formata_anuncio(&estado->pedidos[livre], texto, sizeof(texto));
        anuncia(estado, texto);
        pthread_cond_signal(&estado->cond);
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

void cmd_aceita(Estado *estado, int idx, int fd, const char *corpo) {
    int id;
    char resposta[200];

    if (sscanf(corpo, "%d", &id) != 1) {
        responde(fd, "texto", "Uso: aceita <id>");
        return;
    }

    pthread_mutex_lock(&estado->mutex);
    Estafeta *e = &estado->estafetas[idx];

    if (e->pedido != -1) {
        snprintf(resposta, sizeof(resposta), "Ja tem uma entrega em curso (pedido %d).",
                 estado->pedidos[e->pedido].id);
    } else {
        int pos = -1;
        for (int i = 0; i < MAX_PEDIDOS; i++) {
            if (estado->pedidos[i].estado != LIVRE && estado->pedidos[i].id == id) {
                pos = i;
                break;
            }
        }

        if (pos == -1) {
            snprintf(resposta, sizeof(resposta), "Pedido %d inexistente.", id);
        } else if (estado->pedidos[pos].estado != POR_ATRIBUIR) {
            snprintf(resposta, sizeof(resposta), "Pedido %d ja foi atribuido a outro estafeta.", id);
        } else {
            Pedido *p = &estado->pedidos[pos];
            p->estado = EM_CURSO;
            p->estafeta = idx;
            p->restante = (int)(p->limite - time(NULL));
            e->pedido = pos;
            if (!p->ja_atribuido) {
                p->ja_atribuido = 1;
                estado->total_atribuidos++;
            }
            snprintf(resposta, sizeof(resposta), "Pedido %d aceite: %s -> %s, %.2f euros.", p->id, p->origem, p->destino, p->valor);
        }
    }
    pthread_mutex_unlock(&estado->mutex);

    responde(fd, "texto", resposta);
}

void cmd_estado(Estado *estado, int idx, int fd) {
    char resposta[200];

    pthread_mutex_lock(&estado->mutex);
    int pos = estado->estafetas[idx].pedido;
    if (pos == -1) {
        snprintf(resposta, sizeof(resposta), "Sem entrega em curso.");
    } else {
        Pedido *p = &estado->pedidos[pos];
        snprintf(resposta, sizeof(resposta), "Entrega em curso: pedido %d, %s -> %s, %.1f kg, %.1f km, %.2f euros.", p->id, p->origem, p->destino, p->peso, p->distancia, p->valor);
    }
    pthread_mutex_unlock(&estado->mutex);

    responde(fd, "texto", resposta);
}

void cmd_entregue(Estado *estado, int idx, int fd) {
    char resposta[200];

    pthread_mutex_lock(&estado->mutex);
    Estafeta *e = &estado->estafetas[idx];

    if (e->pedido == -1) {
        snprintf(resposta, sizeof(resposta), "Nao tem nenhuma entrega em curso.");
    } else {
        Pedido *p = &estado->pedidos[e->pedido];

        e->ganhos += p->valor;
        e->entregas++;
        estado->total_concluidos++;
        estado->valor_total += p->valor;

        snprintf(resposta, sizeof(resposta), "Entrega do pedido %d concluida: +%.2f euros.",
                 p->id, p->valor);

        p->estado = LIVRE;        
        e->pedido = -1;
    }
    pthread_mutex_unlock(&estado->mutex);

    responde(fd, "texto", resposta);
}

void cmd_ganhos(Estado *estado, int idx, int fd) {
    char resposta[200];

    pthread_mutex_lock(&estado->mutex);
    snprintf(resposta, sizeof(resposta), "Ganhos: %.2f euros (%d entregas).",
             estado->estafetas[idx].ganhos, estado->estafetas[idx].entregas);
    pthread_mutex_unlock(&estado->mutex);

    responde(fd, "texto", resposta);
}


void *thread_estafeta(void *arg) {
    ArgEstafeta *a = arg;
    Estado *estado = a->estado;
    char pipe_in[64], pipe_out[64];

    snprintf(pipe_in,  sizeof(pipe_in),  "/tmp/estafeta_%d_in",  a->pid);
    snprintf(pipe_out, sizeof(pipe_out), "/tmp/estafeta_%d_out", a->pid);

    // Mesma ordem do estafeta: primeiro _out (a central le), depois _in (a central escreve)
    int fd_le = open(pipe_out, O_RDONLY);
    int fd_escreve = -1;
    int saiu_com_sai = 0;
    if (fd_le != -1) {
        fd_escreve = open(pipe_in, O_WRONLY);
    }

    if (fd_le == -1 || fd_escreve == -1) {
        perror("[Erro] Falha ao abrir os FIFOs do estafeta");
    } else if (a->indice == -1) {
        responde(fd_escreve, "recusa", a->motivo);
    } else {
        fcntl(fd_escreve, F_SETFL, O_NONBLOCK);
        responde(fd_escreve, "texto", "Registado com sucesso.");

        pthread_mutex_lock(&estado->mutex);
        estado->estafetas[a->indice].fd_escreve = fd_escreve;
        for (int i = 0; i < MAX_PEDIDOS; i++) {
            if (estado->pedidos[i].estado == POR_ATRIBUIR) {
                char texto[200];
                formata_anuncio(&estado->pedidos[i], texto, sizeof(texto));
                responde(fd_escreve, "texto", texto);
            }
        }
        pthread_mutex_unlock(&estado->mutex);

        

        Mensagem m;
        while (read(fd_le, &m, sizeof(m)) == sizeof(m)) {
            m.tipo[sizeof(m.tipo) - 1] = '\0';
            m.corpo[sizeof(m.corpo) - 1] = '\0';

            if (strcmp(m.tipo, "sai") == 0) {
                saiu_com_sai = 1;
                break;
            } else if (strcmp(m.tipo, "aceita") == 0) {
                cmd_aceita(estado, a->indice, fd_escreve, m.corpo);
            } else if (strcmp(m.tipo, "estado") == 0) {
                cmd_estado(estado, a->indice, fd_escreve);
            } else if (strcmp(m.tipo, "entregue") == 0) {
                cmd_entregue(estado, a->indice, fd_escreve);
            } else if (strcmp(m.tipo, "ganhos") == 0) {
                cmd_ganhos(estado, a->indice, fd_escreve);
            } else {
                responde(fd_escreve, "texto", "Comando desconhecido.");
            }
        }
    }

    if (a->indice != -1) {
        pthread_mutex_lock(&estado->mutex);

        Estafeta *e = &estado->estafetas[a->indice];
        e->ativo = 0;
        e->fd_escreve = -1;      

        if (e->pedido != -1) {
            Pedido *p = &estado->pedidos[e->pedido];

            if (saiu_com_sai) {
                p->estado = POR_ATRIBUIR;
                p->estafeta = -1;
                p->limite = time(NULL) + p->restante;

                char texto[200];
                formata_anuncio(p, texto, sizeof(texto));
                anuncia(estado, texto);
                pthread_cond_signal(&estado->cond);
            } else {
                p->estado = LIVRE;
                estado->total_perdidos++;
            }
            e->pedido = -1;
        }

        pthread_mutex_unlock(&estado->mutex);
        printf("\n[Admin] Estafeta '%s' saiu.\n", a->nome);
    }

    if (fd_le != -1)
        close(fd_le);
    if (fd_escreve != -1) 
        close(fd_escreve);

    unlink(pipe_in);
    unlink(pipe_out);

    free(a);
    return NULL;
}

void trata_registo(Estado *estado, const char *corpo) {
    int pid;
    char nome[50];

    if (sscanf(corpo, "%d %49s", &pid, nome) != 2) {
        fprintf(stderr, "[Aviso] Registo invalido ignorado: %s\n", corpo);
        return;
    }

    ArgEstafeta *a = malloc(sizeof(ArgEstafeta));
    if (a == NULL) {
        perror("[Erro] malloc");
        return;
    }
    a->estado = estado;
    a->pid = pid;
    a->indice = -1;
    a->motivo[0] = '\0';
    strcpy(a->nome, nome);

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
        strcpy(a->motivo, "Recusado: ja existe um estafeta com esse nome.");
        printf("\n[Admin] Registo de '%s' recusado: nome ja em uso.\n", nome);
    } else if (ativos >= estado->max_estafetas) {
        strcpy(a->motivo, "Recusado: a central atingiu o numero maximo de estafetas.");
        printf("\n[Admin] Registo de '%s' recusado: central cheia.\n", nome);
    } else {
        estado->estafetas[livre].ativo = 1;
        estado->estafetas[livre].pid = pid;
        strcpy(estado->estafetas[livre].nome, nome);
        estado->estafetas[livre].fd_escreve = -1;
        estado->estafetas[livre].pedido = -1;
        estado->estafetas[livre].ganhos = 0;
        estado->estafetas[livre].entregas = 0;
        a->indice = livre;
        printf("\n[Admin] Estafeta '%s' registado (pid %d).\n", nome, pid);
    }

    pthread_t t;
    if (pthread_create(&t, NULL, thread_estafeta, a) != 0) {
        perror("[Erro] Falha ao criar a thread do estafeta");
        if (a->indice != -1) estado->estafetas[a->indice].ativo = 0;
        free(a);
    } else {
        pthread_detach(t);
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

void *thread_prazos(void *arg) {
    Estado *estado = arg;

    pthread_mutex_lock(&estado->mutex);
    while (1) {
        time_t agora = time(NULL);
        time_t proximo = 0;                   

        for (int i = 0; i < MAX_PEDIDOS; i++) {
            Pedido *p = &estado->pedidos[i];
            if (p->estado != POR_ATRIBUIR)
                continue;

            if (p->limite <= agora) {          
                printf("\n[Admin] Pedido %d expirou.\n", p->id);
                p->estado = LIVRE;
                estado->total_expirados++;
            } else if (proximo == 0 || p->limite < proximo) {
                proximo = p->limite;          
            }
        }

        if (proximo == 0) {
            pthread_cond_wait(&estado->cond, &estado->mutex);
        } else {
            struct timespec ate = { proximo, 0 };
            pthread_cond_timedwait(&estado->cond, &estado->mutex, &ate);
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

    if (config.prazo_aceita < 1) {
        fprintf(stderr, "[Erro] PRAZOACEITA tem de ser pelo menos 1.\n");
        exit(EXIT_FAILURE);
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

    estado.prazo_aceita = config.prazo_aceita;
    pthread_cond_init(&estado.cond, NULL);

    pthread_t t_pipe;
    if (pthread_create(&t_pipe, NULL, thread_le_pipe, &estado) != 0) {
        perror("[Erro] Falha ao criar a thread do pipe");
        encerra_tarifador(&tar);
        exit(EXIT_FAILURE);
    }

     pthread_t t_prazos;
    if (pthread_create(&t_prazos, NULL, thread_prazos, &estado) != 0) {
        perror("[Erro] Falha ao criar a thread dos prazos");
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
            int atribuidos = estado.total_atribuidos;
            int concluidos = estado.total_concluidos;
            float valor_total = estado.valor_total;
            int perdidos = estado.total_perdidos;
            int expirados = estado.total_expirados;
            pthread_mutex_unlock(&estado.mutex);

            printf("\n--- ESTATISTICAS ---\n");
            printf("Pedidos recebidos: %d\n", recebidos);
            printf("Pedidos atribuidos: %d\n", atribuidos);
            printf("Pedidos concluidos: %d\n", concluidos);
            printf("Pedidos expirados: %d\n", expirados);
            printf("Pedidos perdidos: %d\n", perdidos);
            printf("Valor total das entregas: %.2f euros\n", valor_total);
            printf("--------------------\n");
                    
        } else if(strcmp(comando, "pedidos") == 0){
            pthread_mutex_lock(&estado.mutex);

            printf("--- PEDIDOS ---\n");
            int n=0;
            for (int i=0; i < MAX_PEDIDOS; i++){
                Pedido *p = &estado.pedidos[i];
                if(p->estado == LIVRE)
                    continue;

                char info[80];
                if (p->estado == POR_ATRIBUIR)
                    snprintf(info, sizeof(info), "por atribuir");
                else
                    snprintf(info, sizeof(info), "em curso: %s", estado.estafetas[p->estafeta].nome);

                printf("%d: %s -> %s, %.1f kg, %.1f km, %.2f euros [%s]\n", p->id, p->origem, p->destino, p->peso, p->distancia, p->valor, info);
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

        } else if (strcmp(comando, "prazo") == 0){
            int n;
            if (sscanf(linha, "prazo %d", &n) == 1 && n>0){
                pthread_mutex_lock(&estado.mutex);
                estado.prazo_aceita = n;
                pthread_mutex_unlock(&estado.mutex);
                printf("[Admin] Novo prazo de aceitacao: %d segundos.\n", n);
            } else{
                printf("[Erro] Usa: prazo <segundos>\n");
            }
        } else {
            printf("[Erro] Comando desconhecido.\n");
        }
    }
   
    encerra_tarifador(&tar);

    return 0;
}