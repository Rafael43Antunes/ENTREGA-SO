#ifndef CENTRAL_H
#define CENTRAL_H

#include <sys/types.h>
#include <pthread.h>
#include <time.h>


#define DEFAULT_MAXESTAFETAS 10
#define DEFAULT_PRAZOACEITA 30
#define MAX_PEDIDOS 30
#define LIMITE_ESTAFETAS 20

typedef struct{
    int pipe_ct[2]; //pipe direção central - tarifador, ou seja, central escreve (1) tarifador lê (0)
    int pipe_tc[2]; //pipe direção tarifador - central, ou seka, tarifador escreve (1) central lê (0)
    pid_t pid;
    pthread_mutex_t mutex;
} Tarifador;

// Estrutura para armazenar os parâmetros de funcionamento da central
typedef struct {
    int max_estafetas;
    int prazo_aceita;
    char *bindir;        
    char *central_pipe; 

} ConfigCentral;

// 3. Estruturas das mensagens
typedef struct {
    char tipo[12];
} MsgGenerica;

// Estafeta -> central (e todas as mensagens do CENTRAL_PIPE)
typedef struct {
    char tipo[12];
    char corpo[50];
} Mensagem;

// Central -> estafeta (pipe privado do estafeta)
typedef struct {
    char tipo[12];
    char corpo[200];
} MsgCentral;

typedef struct {
    char tipo[12];
    int codigo_status;
    char info[50];
} MsgResposta;

typedef struct {
    char nome_pipe_central[256];
} ConfigEstafeta;

typedef struct {
    char tipo[12];
    char nome[50];
    pid_t pid;
} RegistoEst;

void inicia_tarifador(Tarifador *tar, const char *bindir);

typedef enum { LIVRE, POR_ATRIBUIR, EM_CURSO } EstadoPedido;

typedef struct {
    EstadoPedido estado;
    int id;
    char origem[16];
    char destino[16];
    float peso;
    float distancia;
    float valor;
    int estafeta;
    int ja_atribuido;
    time_t limite;    
    int restante;
} Pedido;

typedef struct {
    int ativo;            
    char nome[50];
    pid_t pid;
    int fd_escreve;
    int pedido;
    float ganhos;
    int entregas;
} Estafeta;

typedef struct {
    Tarifador *tar;
    int fd_pipe;    
    int max_estafetas;  
    Estafeta estafetas[LIMITE_ESTAFETAS];            
    Pedido pedidos[MAX_PEDIDOS];
    int total_recebidos;
    pthread_mutex_t mutex;
    int total_atribuidos;
    int total_concluidos;
    float valor_total;  
    int total_perdidos;
    int prazo_aceita;
    int total_expirados;
    pthread_cond_t cond;     
} Estado;



#endif // CENTRAL_H
