# Isolani Chess Engine

Isolani 2.0 é uma engine de xadrez escrita em C++20, implementada do zero e compatível com o protocolo UCI. O nome faz referência ao peão isolado de dama. O projeto prioriza regras corretas, busca reproduzível e uma base de código enxuta; não publica rating Elo nem alegações de força competitiva.

## Requisitos

- CMake 3.20 ou superior.
- Compilador C++20: GCC, Clang, Apple Clang ou MSVC.
- Ferramentas de build suportadas pelo CMake e biblioteca de threads do sistema.

Não há dependências externas de bibliotecas para compilar a engine.

## Compilação

### Linux e macOS

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

O executável será `build/isolani`.

### Windows (PowerShell)

Com Visual Studio ou Build Tools instalados:

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Com Visual Studio, o executável normalmente estará em `build\Release\isolani.exe`. Em geradores de configuração única, como MinGW Makefiles, estará em `build\isolani.exe`.

Para executar também o teste profundo de perft, que pode levar consideravelmente mais tempo:

```sh
ctest --test-dir build -L full --output-on-failure
```

## Uso em uma interface de xadrez

Inicie o executável sem argumentos para abrir a interface UCI no `stdin`/`stdout`, ou passe `uci` explicitamente:

```sh
./build/isolani
./build/isolani uci
```

No Windows, substitua o caminho pelo executável `isolani.exe`. Na interface gráfica, adicione esse binário como engine UCI. A engine responde a `uci` e `isready`, recebe posições via `position` e inicia a busca com `go`. A busca roda em uma thread própria para que comandos `stop` e `quit` possam ser processados enquanto ela está ativa.

### Opções UCI

| Opção | Padrão | Descrição |
| --- | ---: | --- |
| `Hash` | 128 MB | Tamanho da tabela de transposição; intervalo aceito de 1 a 2048 MB. |
| `OwnBook` | false | Habilita o uso do livro de aberturas carregado. |
| `BookFile` | vazio | Caminho para um livro Polyglot `.bin`; definir o caminho carrega o arquivo e habilita `OwnBook`. |
| `UseNNUE` | true | Usa a avaliação neural quando uma rede está carregada; sem rede, a avaliação clássica continua ativa. |
| `EvalFile` | vazio | Caminho para uma rede `.nnue`. O arquivo contém o cabeçalho `ISOLANI_NNUE_V1` seguido da estrutura binária `Network` deste build. Um valor vazio descarrega a rede. |

A engine não inclui um livro de aberturas. Quando um livro Polyglot externo é configurado, escolhe uma jogada legal por peso.

O módulo NNUE usa a arquitetura `(768 -> 256)x2 -> 1`, com pesos quantizados em `int16_t` e acumuladores atualizados incrementalmente durante os lances.

A busca aceita limites de profundidade, nós e tempo (`go depth`, `go nodes`, `go movetime`), controles de relógio (`wtime`, `btime`, `winc`, `binc`, `movestogo`) e `go infinite`. `ponder`, `searchmoves` e o limite `mate` não são implementados; esses campos não restringem a busca.

## Recursos da engine

- **Representação e regras:** bitboards de 64 bits, ataques deslizantes por Magic Bitboards, geração de jogadas legais e tratamento de roque, en passant e promoções.
- **Busca:** aprofundamento iterativo, negamax fail-soft com poda alpha-beta, Principal Variation Search, janelas de aspiração, quiescence search e tabela de transposição.
- **Redução da árvore de busca:** inclui null-move pruning, late-move reductions, razoring e futility pruning.
- **Ordenação de jogadas:** jogada da tabela de transposição, capturas ordenadas por MVV-LVA/SEE, killer moves e heurísticas de histórico e countermove.
- **Avaliação:** rede NNUE opcional com fallback para a avaliação tapered clássica de meio-jogo/final, material, tabelas peça-casa, par de bispos, estrutura de peões, mobilidade, atividade de torres, segurança do rei e termos de finais para peões passados e torres.
- **Detecção de empate:** repetição de posição e regra dos 50 lances.
- **Integridade de posição:** FEN validado e hash Zobrist atualizado incrementalmente.
- **Livro opcional:** leitura de livros Polyglot binários e escolha ponderada de jogadas.

A engine não anuncia suporte a busca ponderada (`ponder`) nem a busca multipv.

## Ferramentas de linha de comando

Além do modo UCI, o executável oferece comandos de diagnóstico e análise. Sem FEN, usam a posição inicial.

```sh
./build/isolani help
./build/isolani perft 5
./build/isolani divide 4
./build/isolani suite
./build/isolani bench
./build/isolani eval
./build/isolani search 12
./build/isolani movetime 1000
```

`perft` conta nós; `divide` detalha a contagem por jogada de raiz; `suite` compara posições padrão com contagens conhecidas; `bench` executa um benchmark fixo; `eval` mostra a avaliação estática; `search` limita a profundidade; `movetime` limita o tempo em milissegundos. Os comandos de posição aceitam uma FEN após o argumento de profundidade ou tempo, por exemplo:

```sh
./build/isolani eval "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
./build/isolani search 10 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
```

## Testes

O projeto inclui testes de tabuleiro, geração de jogadas e perft, hash Zobrist, busca, NNUE, protocolo UCI e livros Polyglot. `ctest --test-dir build --output-on-failure` roda todos os testes, incluindo o perft profundo. Use `ctest --test-dir build -LE full --output-on-failure` para excluir o teste profundo ou `-L full` para executar somente esse teste.
