#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <omp.h>

#define ARQUIVO "all_laps.csv"
#define TAM_LINHA 2000000

const double RHO_AR = 1.225;
const double CD = 0.75;
const double AREA = 1.4;
const double T0_DEGRADACAO = 0.1;
const double K_C3 = 0.040;

struct Resultado {
    double soma_downforce;
    double soma_degradacao;
    long long frenagens;
    long long max_rpm;
    long long pontos;
};

int ler_idade_pneu(char *linha) {
    char *p = linha;

    for (int i = 0; i < 10; i++) {
        p = strchr(p, ',');
        if (p == NULL) return 1;
        p++;
    }

    int idade = atoi(p);
    if (idade < 0 || idade > 100) idade = 1;

    return idade;
}

void acumular_ponto(int speed, int rpm, int brake, int idade,
                    double *soma_downforce, double *soma_degradacao,
                    long long *frenagens, long long *max_rpm,
                    long long *pontos) {
    double v_ms = speed / 3.6;

    *soma_downforce += 0.5 * RHO_AR * v_ms * v_ms * CD * AREA;
    *soma_degradacao += T0_DEGRADACAO * exp(K_C3 * idade);

    if (rpm > *max_rpm) *max_rpm = rpm;
    if (brake == 1 && speed > 200) (*frenagens)++;

    (*pontos)++;
}

void processar_linha(char *linha, int *idade,
                     double *soma_downforce, double *soma_degradacao,
                     long long *frenagens, long long *max_rpm,
                     long long *pontos) {
    if (strncmp(linha, "20", 2) == 0 && linha[4] == ',')
        *idade = ler_idade_pneu(linha);

    char *ptr_brake = strstr(linha, "\"\"brake\"\":");

    while (ptr_brake != NULL) {
        char *ptr_rpm = strstr(ptr_brake, "\"\"rpm\"\":");
        char *ptr_speed = NULL;

        if (ptr_rpm != NULL)
            ptr_speed = strstr(ptr_rpm, "\"\"speed\"\":");

        if (ptr_rpm != NULL && ptr_speed != NULL) {
            int brake = atoi(ptr_brake + 10);
            int rpm = atoi(ptr_rpm + 8);
            int speed = atoi(ptr_speed + 10);

            acumular_ponto(speed, rpm, brake, *idade,
                           soma_downforce, soma_degradacao,
                           frenagens, max_rpm, pontos);
        }

        ptr_brake = strstr(ptr_brake + 10, "\"\"brake\"\":");
    }
}

Resultado processar_serial() {
    Resultado r = {0.0, 0.0, 0, 0, 0};
    FILE *arquivo = fopen(ARQUIVO, "rb");

    if (arquivo == NULL) {
        printf("Erro ao abrir %s.\n", ARQUIVO);
        exit(1);
    }

    char *linha = (char *)malloc(TAM_LINHA);
    if (linha == NULL) {
        printf("Erro ao alocar memoria.\n");
        fclose(arquivo);
        exit(1);
    }

    int idade = 1;

    fgets(linha, TAM_LINHA, arquivo);

    while (fgets(linha, TAM_LINHA, arquivo) != NULL) {
        processar_linha(linha, &idade,
                        &r.soma_downforce, &r.soma_degradacao,
                        &r.frenagens, &r.max_rpm, &r.pontos);
    }

    free(linha);
    fclose(arquivo);

    return r;
}

void processar_bloco(long inicio_bloco, long fim_bloco,
                     double *soma_downforce, double *soma_degradacao,
                     long long *frenagens, long long *max_rpm,
                     long long *pontos) {
    FILE *arquivo = fopen(ARQUIVO, "rb");
    if (arquivo == NULL) {
        printf("Erro ao abrir %s.\n", ARQUIVO);
        return;
    }

    char *linha = (char *)malloc(TAM_LINHA);
    if (linha == NULL) {
        printf("Erro ao alocar memoria.\n");
        fclose(arquivo);
        return;
    }

    int idade = 1;

    if (inicio_bloco == 0) {
        fgets(linha, TAM_LINHA, arquivo);
    } else {
        fseek(arquivo, inicio_bloco - 1, SEEK_SET);

        // Ajusta o inicio para nao ler uma linha pela metade.
        if (fgetc(arquivo) != '\n') {
            int c;
            while ((c = fgetc(arquivo)) != EOF && c != '\n') {}
        }
    }

    while (ftell(arquivo) < fim_bloco) {
        if (fgets(linha, TAM_LINHA, arquivo) == NULL) break;

        processar_linha(linha, &idade,
                        soma_downforce, soma_degradacao,
                        frenagens, max_rpm, pontos);
    }

    free(linha);
    fclose(arquivo);
}

Resultado processar_paralelo(int P, long tamanho) {
    double soma_downforce = 0.0;
    double soma_degradacao = 0.0;
    long long frenagens = 0;
    long long max_rpm = 0;
    long long pontos = 0;

    #pragma omp parallel num_threads(P) \
        reduction(+:soma_downforce, soma_degradacao, frenagens, pontos) \
        reduction(max:max_rpm)
    {
        int id = omp_get_thread_num();
        int total_threads = omp_get_num_threads();

        long inicio_bloco = (long)((long long)tamanho * id / total_threads); 
        long fim_bloco = (long)((long long)tamanho * (id + 1) / total_threads);
        
        processar_bloco(inicio_bloco, fim_bloco,
                        &soma_downforce, &soma_degradacao,
                        &frenagens, &max_rpm, &pontos);
    }

    Resultado r = {
        soma_downforce, soma_degradacao, frenagens, max_rpm, pontos
    };

    return r;
}

int main(int argc, char *argv[]) {
    int threads_teste[5] = {1, 2, 4, 8, 16};
    int rodadas = 3;

    double melhor_serial = 0.0;
    double melhor_paralelo[5] = {0.0, 0.0, 0.0, 0.0, 0.0};

    Resultado resultado_serial = {0.0, 0.0, 0, 0, 0};
    Resultado resultados_paralelos[5];

    FILE *arquivo = fopen(ARQUIVO, "rb");
    if (arquivo == NULL) {
        printf("Nao foi possivel abrir %s.\n", ARQUIVO);
        return 1;
    }

    fseek(arquivo, 0, SEEK_END);
    long tamanho = ftell(arquivo);
    fclose(arquivo);

    if (tamanho <= 0) {
        printf("Arquivo vazio ou tamanho invalido.\n");
        return 1;
    }

    printf("Processadores logicos disponiveis: %d\n", omp_get_num_procs());
    printf("Tamanho do arquivo: %.2f GB\n", tamanho / 1073741824.0);

    for (int rodada = 0; rodada < rodadas; rodada++) {
        double inicio = omp_get_wtime();
        Resultado atual_serial = processar_serial();
        double tempo = omp_get_wtime() - inicio;

        if (rodada == 0 || tempo < melhor_serial) {
            melhor_serial = tempo;
            resultado_serial = atual_serial;
        }

        for (int t = 0; t < 5; t++) {
            inicio = omp_get_wtime();
            Resultado atual = processar_paralelo(threads_teste[t], tamanho);
            tempo = omp_get_wtime() - inicio;

            if (rodada == 0 || tempo < melhor_paralelo[t]) {
                melhor_paralelo[t] = tempo;
                resultados_paralelos[t] = atual;
            }
        }

        printf("Rodada %d de %d concluida.\n", rodada + 1, rodadas);
    }

    printf("\nTempo Serial (s) | Threads | Tempo Paralelo(s) | Speedup | Eficiencia\n");
    printf("---------------------------------------------------------------------\n");

    FILE *saida = fopen("resultados.csv", "w");
    if (saida == NULL) {
        printf("Nao foi possivel criar resultados.csv.\n");
        return 1;
    }

    fprintf(saida, "Tempo Serial (s),Threads,Tempo Paralelo(s),Speedup,Eficiencia\n");

    int todos_conferem = 1;

    for (int t = 0; t < 5; t++) {
        int P = threads_teste[t];
        double speedup = melhor_serial / melhor_paralelo[t];
        double eficiencia = speedup / P;

        if (resultados_paralelos[t].pontos != resultado_serial.pontos ||
            resultados_paralelos[t].frenagens != resultado_serial.frenagens ||
            resultados_paralelos[t].max_rpm != resultado_serial.max_rpm) {
            todos_conferem = 0;
        }

        printf("%-16.4f | %-7d | %-18.4f | %-7.2f | %.2f\n",
               melhor_serial, P, melhor_paralelo[t], speedup, eficiencia);

        fprintf(saida, "%.6f,%d,%.6f,%.6f,%.6f\n",
                melhor_serial, P, melhor_paralelo[t], speedup, eficiencia);
    }

    fclose(saida);

    printf("\nResultado paralelo confere com o serial: %s\n",
           todos_conferem ? "sim" : "NAO");

    printf("\nPontos processados: %lld\n", resultado_serial.pontos);
    printf("Downforce total: %.2f N\n", resultado_serial.soma_downforce);
    printf("Degradacao total: %.4f\n", resultado_serial.soma_degradacao);
    printf("Frenagens pesadas (>200 km/h): %lld\n", resultado_serial.frenagens);
    printf("RPM maximo: %lld\n", resultado_serial.max_rpm);

    FILE *resumo = fopen("resumo.csv", "w");
    if (resumo == NULL) {
        printf("Nao foi possivel criar resumo.csv.\n");
        return 1;
    }

    fprintf(resumo, "Pontos,Downforce total,Degradacao total,Frenagens pesadas,RPM maximo,Validacao\n");
    fprintf(resumo, "%lld,%.10f,%.10f,%lld,%lld,%s\n",
            resultado_serial.pontos,
            resultado_serial.soma_downforce,
            resultado_serial.soma_degradacao,
            resultado_serial.frenagens,
            resultado_serial.max_rpm,
            todos_conferem ? "sim" : "NAO");

    fclose(resumo);

    (void)argc;
    (void)argv;

    return todos_conferem ? 0 : 2;
}
