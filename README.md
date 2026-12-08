# Combinando RLAF e ImitSAT para guiar a ramificação do Glucose

Projeto final da disciplina **Redes Neurais e Aprendizado Profundo** (Universidade de Brasília, 2026/2, Prof. Díbio Leandro Borges), feito por Henrique Torres de Lima.

## Contexto

O trabalho parte de dois artigos do ICLR 2026 que usam redes neurais para guiar a escolha de variáveis em provadores SAT do tipo CDCL:

- **RLAF**: uma rede neural de grafos (GNN) lê a fórmula uma única vez, antes da busca, e atribui a cada variável um peso e uma polaridade. Esses valores são injetados no Glucose e modulam a heurística VSIDS. A rede é treinada por reforço, com o número de decisões do provador como recompensa.
- **ImitSAT**: um Transformer (Perceiver AR) é consultado durante a busca e propõe o próximo literal de decisão. Ele é treinado por imitação dos *KeyTraces* do MiniSAT, isto é, do caminho de decisões sem os ramos desfeitos por *backtracking*.

Como os dois métodos atuam em momentos diferentes da busca, a pergunta de pesquisa foi se eles se complementam: consultar o ImitSAT, com um orçamento de **B** consultas e a partir de **N** conflitos, num Glucose já guiado pelo RLAF reduz o número de decisões e o tempo em relação ao RLAF sozinho?

O resultado foi negativo. Com N = 0 o ImitSAT piora o RLAF, e com N ≥ 1 ele fica neutro nas decisões e só acrescenta o custo das consultas. Sem o RLAF, o ImitSAT ajustado reduz um pouco as decisões do Glucose puro.

## Estrutura

```
RLAF/                         código do RLAF (treino e avaliação da GNN)
  solvers/glucose/            Glucose original (referência pura)
  solvers/glucose_weighted/   Glucose com pesos do RLAF e o gancho de consulta ao ImitSAT
  runs/GNN_Glucose_3SAT_red2/ modelo RLAF treinado neste trabalho (best.pt, config e log do treino)
ImitSAT/                      código do ImitSAT (modelo, geração de dados, treino e servidor TCP)
  model_ckpt_ajustado/        tokenizador; o ImitSAT.npz do modelo ajustado deve ser colocado aqui
  model_config/               configuração original e as duas etapas do ajuste fino
```

## Modificações feitas

### No Glucose ponderado (`RLAF/solvers/glucose_weighted`)

- **`core/ImitClient.h`** (novo): cliente TCP mínimo que conecta ao servidor do ImitSAT, envia a fórmula uma vez (`hello`) e pede a próxima decisão (`decide`). Qualquer falha de rede faz o provador seguir apenas com o VSIDS.
- **`core/Solver.cc` e `core/Solver.h`**: a cada decisão, o Glucose calcula a escolha do VSIDS ponderado pelo RLAF. Se ainda há orçamento e já ocorreram pelo menos N conflitos, consulta o ImitSAT. Uma resposta válida (variável existente, livre e não eliminada pelo pré-processamento) substitui a escolha do VSIDS, e uma resposta inválida mantém a escolha original. O prefixo de *KeyTrace* que o modelo espera é reconstruído diretamente a partir da pilha de atribuições do Glucose.
- **`core/Dimacs.h`**: guarda o texto da fórmula lida para enviá-lo ao servidor.
- **`simp/Main.cc`**: imprime as estatísticas `imit_queries`, `imit_legal`, `imit_same_var`, `imit_same_lit`, `imit_errors` e `imit_ms`.

Novas opções do binário, todas desligadas por padrão (sem elas, a busca é idêntica à original):

| Opção | Significado |
|---|---|
| `-imit-limit=B` | orçamento de consultas por fórmula (0 desliga o gancho) |
| `-imit-after=N` | só consulta depois de N conflitos |
| `-imit-host`, `-imit-port`, `-imit-timeout-ms` | endereço do servidor e tempo limite por resposta |
| `-imit-log=1` | imprime uma linha por consulta |

### No código Python do RLAF

- **`src/solving/solver.py`**: lê as estatísticas `imit_*` para que elas apareçam no CSV de resultados.

### No ImitSAT

- **`integration/kissat/ImitSAT_server.py`**: o servidor original guardava uma única fórmula para todas as conexões. Como o avaliador do RLAF roda quatro processos do Glucose em paralelo, a fórmula de um substituía a dos outros. O servidor passou a guardar uma fórmula por conexão e a atender as consultas em série, já que todas usam o mesmo modelo na mesma GPU.
- **`train_ImitSAT.py`**: ajustes para fazer o ajuste fino numa GPU de 6 GB (acúmulo de gradientes, liberação dos buffers antigos, número máximo de passos, agenda de taxa de aprendizado com decaimento cosseno).
- **`generate_dataset/extract_keytrace.py`**: opção `--chunksize` para paralelizar a extração com poucos arquivos.
- **`model_config/ImitSAT_config_200.json` e `ImitSAT_config_200_run2.json`**: configurações das duas etapas do ajuste fino, descritas abaixo.

## Pesos do ImitSAT

Os pesos não estão incluídos neste repositório por causa do tamanho (cerca de 640 MB cada).

**Modelo original.** Os pesos publicados pelos autores, treinados com fórmulas de até 100 variáveis, estão disponíveis no link "Model ImitSAT" do `ImitSAT/README.md` (Google Drive) e no Hugging Face, em <https://huggingface.co/zeweizhang/ImitSAT>. Para usá-los, coloque o `ImitSAT.npz` e o `tokenizer/` numa pasta `ImitSAT/model_ckpt/`.

**Modelo ajustado.** Foi obtido por ajuste fino dos pesos originais em fórmulas de 150 a 200 variáveis, mais próximas das fórmulas de teste do RLAF (250 e 300 variáveis). Os passos foram os seguintes, todos dentro de `ImitSAT/`:

1. **Geração das fórmulas.** Foram geradas 4.000 fórmulas 3-SAT plantadas (satisfatíveis por construção) de 150 a 200 variáveis para treino e outras 200 para avaliação:
   ```bash
   python -m generate_dataset.gen_cnf_buckets --vars-min 150 --vars-max 200 --samples 4000 \
       --ratio-min 3.0 --ratio-max 4.4 --seed 7 --out-dir dataset/train_raw_200
   python -m generate_dataset.gen_cnf_buckets --vars-min 150 --vars-max 200 --samples 200 \
       --ratio-min 3.0 --ratio-max 4.4 --seed 99 --out-dir dataset/eval_raw_200
   ```
2. **Extração dos KeyTraces.** Cada fórmula foi resolvida pelo MiniSAT e o seu KeyTrace foi convertido em amostras de treino, num total de 171.365 amostras de treino e 8.669 de avaliação:
   ```bash
   python -m generate_dataset.extract_keytrace --raw-dir dataset/train_raw_200 --out-dir dataset/train_200 \
       --workers 4 --chunksize 4
   ```
3. **Primeira etapa** (`ImitSAT_config_200.json`): a partir dos pesos originais, uma época com taxa de aprendizado constante de 7,5e-6. O resultado fica em `model_ckpt_200/ImitSAT_epoch0.npz`.
   ```bash
   XLA_PYTHON_CLIENT_PREALLOCATE=false XLA_PYTHON_CLIENT_MEM_FRACTION=0.85 \
       python train_ImitSAT.py --config model_config/ImitSAT_config_200.json --resume_dir ./model_ckpt/
   ```
4. **Segunda etapa** (`ImitSAT_config_200_run2.json`): a partir do fim da primeira, duas épocas com taxa de 5e-5, aquecimento de 500 atualizações e decaimento cosseno até 5e-6. O `--resume_dir` precisa conter o `ImitSAT.npz` da primeira etapa e o `tokenizer/`. O modelo ajustado é o último checkpoint, `model_ckpt_200_run2/ImitSAT_epoch1.npz`, que deve ser copiado como `model_ckpt_ajustado/ImitSAT.npz`.

Nas duas etapas, cada passo usou lotes de 4 amostras com gradientes acumulados ao longo de 8 lotes (lote efetivo de 32), o que cabe numa GTX 1060 de 6 GB. A primeira etapa levou cerca de 3 h e a segunda cerca de 6 h. No conjunto de avaliação, a perda caiu de 13,89 (modelo original) para 5,66 e a acurácia subiu de 0,23% para 2,20%.

## Como reproduzir

Os ambientes seguem os README originais de cada projeto: um ambiente com PyTorch para o RLAF (`RLAF/README.md`) e outro com JAX para o ImitSAT (`ImitSAT/requirements.txt`).

1. **Dados.** As fórmulas de treino e teste do RLAF não estão incluídas. Baixe o `data.zip` indicado em `RLAF/README.md` e descompacte dentro de `RLAF/`.
2. **Provadores.** Dentro de `RLAF/`, rode `bash build_solvers.sh`.
3. **Servidor do ImitSAT**, dentro de `ImitSAT/`, com o `ImitSAT.npz` já em `model_ckpt_ajustado/` (ou use `--model-dir ./model_ckpt/` para o modelo original):
   ```bash
   XLA_PYTHON_CLIENT_PREALLOCATE=false python -m integration.kissat.ImitSAT_server \
       --port 8765 --model-dir ./model_ckpt_ajustado/
   ```
   A variável `XLA_PYTHON_CLIENT_PREALLOCATE=false` evita que o JAX reserve 75% da memória da GPU, o que deixaria a GNN do RLAF sem memória.
4. **Avaliação**, dentro de `RLAF/`:
   ```bash
   # RLAF sozinho
   python evaluate_guided_solver.py checkpoint=runs/GNN_Glucose_3SAT_red2/best.pt \
       dataset.eval_path='data/test/3sat/250/*.cnf' solver.num_workers=4 save_file=rlaf_250.csv

   # RLAF + ImitSAT com B=3 e N=2
   python evaluate_guided_solver.py checkpoint=runs/GNN_Glucose_3SAT_red2/best.pt \
       dataset.eval_path='data/test/3sat/250/*.cnf' solver.num_workers=4 \
       +solver.params.imit-limit=3 +solver.params.imit-after=2 save_file=rlaf_imit_B3_N2.csv

   # Glucose puro
   python evaluate_base_solver.py solver.solver=glucose \
       dataset.eval_path='data/test/3sat/250/*.cnf' solver.num_workers=4 save_file=glucose_250.csv
   ```
   Para o ImitSAT no Glucose sem RLAF, use `evaluate_base_solver.py` com `solver.solver=glucose_weighted` e as mesmas opções `+solver.params.imit-*`.

O modelo `red2` foi treinado com 150 iterações a partir de um treino anterior de 300 iterações (`from_checkpoint` no `config.yaml`), que não está incluído. O log do treino está em `runs/GNN_Glucose_3SAT_red2/treino_red2.log`.

## Créditos

Este trabalho reutiliza e modifica o código de três projetos. Os direitos e as licenças originais foram mantidos em cada pasta.

- **RLAF**: TÖNSHOFF, J.; GROHE, M. *Learning from Algorithm Feedback: One-Shot SAT Solver Guidance with GNNs*. ICLR 2026. Código em <https://github.com/toenshoff/RLAF>, licença MIT (`RLAF/LICENSE`).
- **ImitSAT**: ZHANG, Z.; LIU, H.; YU, Y.; CHEN, J.; XU, X. *Boolean Satisfiability via Imitation Learning*. ICLR 2026. Código em <https://github.com/zewei-Zhang/ImitSAT>, licença Apache 2.0 (`ImitSAT/LICENSE`). O modelo ajustado parte dos pesos publicados pelos autores.
- **Glucose**: AUDEMARD, G.; SIMON, L. Distribuído com o RLAF, licença MIT (`RLAF/solvers/glucose/LICENSE`).
