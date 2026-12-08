# SanctuaryPort — Diablo III (PS4) no PC

[English](README.md) · Português (Brasil)

[![Me pague um café](https://img.shields.io/badge/Buy%20me%20a%20coffee-FFDD00?style=for-the-badge&logo=buymeacoffee&logoColor=black)](https://buymeacoffee.com/cadugimenek)

Port nativo da versão de PS4 de **Diablo III**: as versões brasileira (CUSA00243), americana
(CUSA00242) e europeia (CUSA00433/CUSA00434) de *Reaper of Souls – Ultimate Evil Edition*. O jogo
base (1.00) roda sozinho; com a atualização 1.46 ou 1.47 (a que a sua versão tiver), que é a
**Eternal Collection**, vêm também o Necromante e os complementos. O código original do jogo roda direto no seu processador, um runtime substitui as
bibliotecas do sistema do PS4, e os gráficos do PS4 são traduzidos para Vulkan. Não há emulação
de CPU.

> [!IMPORTANT]
> **O SanctuaryPort é só o port: o jogo não vem junto e não é distribuído aqui.** Este
> repositório e os downloads trazem apenas o programa que recompila e executa o código do PS4, a
> parte que traduz os gráficos e o launcher. Nenhum arquivo do Diablo III (executável, dados,
> PKGs, chaves ou artes) faz parte do código ou de qualquer download, e nenhum será fornecido.
> Para jogar, você precisa da sua própria cópia, tirada de um PS4 seu.
>
> Este projeto não tem ligação com a Blizzard nem com a Sony. Diablo é marca registrada da
> Blizzard Entertainment, Inc. PlayStation e PS4 são marcas da Sony Interactive Entertainment
> Inc. As trapaças e as temporadas offline só mudam o seu jogo local: nada se conecta aos servidores
> da Blizzard ou da Sony.

## Requisitos

- **Processador:** x86 de 64 bits (Intel ou AMD) com AVX, SSE4.2 e POPCNT, ou seja, Intel Core de 2ª
  geração (Sandy Bridge) / AMD FX ou mais novo. Processadores ARM e o macOS não rodam o jogo.
- **Placa de vídeo:** Vulkan 1.3, com drivers atualizados (NVIDIA, AMD ou Intel).
- **Sistema:** Windows 10 ou 11, ou Linux com glibc 2.39 ou mais nova e `python3`.
- **Jogo:** a sua própria cópia, tirada do seu PS4 (veja *Instalar o jogo*).

## Baixar

Pegue a versão mais nova em [Releases](https://github.com/CaduGimenes/SanctuaryPort/releases):

- **Linux:** `SanctuaryPort-linux-x86_64.AppImage`. Dê permissão de execução e abra. Precisa de uma
  distribuição com glibc 2.39 ou mais nova (SteamOS, Ubuntu 24.04+, Debian 13, Fedora 40+...),
  do `python3` e de uma placa de vídeo com Vulkan 1.3. Saves e configurações ficam em
  `~/.local/share/sanctuaryport`, ou, se você criar uma pasta `SanctuaryPort-data` ao lado do
  AppImage, nessa pasta (modo portátil).
- **Windows:** `SanctuaryPort-windows.zip`. Extraia e abra o `SanctuaryPort.exe` (instruções
  no `README-Windows.txt`). O Python já vem dentro da pasta. É portátil: saves, configurações e
  logs ficam na pasta extraída. Para guardá-los separados do programa (mais fácil de copiar ou
  levar junto), crie uma pasta `SanctuaryPort-data` ao lado do `SanctuaryPort.exe`: tudo passa a
  ir para lá, e a primeira vez copia os saves e as configurações que você já tinha.

Depois siga **Instalar o jogo** abaixo com a sua cópia.

## Compilar a partir do código (Linux)

Só é preciso se você não usar os downloads. Precisa de compilador C/C++ (clang ou gcc), CMake,
Ninja, SDL3, Vulkan, Python 3.10+ e do [rustup](https://rustup.rs) para o launcher. No Ubuntu
24.04, `bash packaging/linux/ci-deps.sh` instala tudo.

```bash
git clone --recursive https://github.com/CaduGimenes/SanctuaryPort.git
cd SanctuaryPort
bash build.sh
cargo build --release --manifest-path launcher-rust/Cargo.toml
```

## Instalar o jogo

1. Tenha os arquivos PKG do **seu** jogo, tirados do seu PS4 (o jogo base, a atualização e, se
   tiver, as DLCs). Este projeto não fornece o jogo nem ajuda a consegui-lo.
2. Abra o launcher (o AppImage, o `SanctuaryPort.exe` ou, compilando,
   `launcher-rust/target/release/sanctuaryport-launcher`), vá em **Jogo** e use
   **Instalar a partir de PKG** escolhendo todos eles. O jogo vai para `~/Games/PS4/CUSA00243`,
   a atualização para `~/Games/PS4/CUSA00243-UPDATE` e as DLCs para `addcont/`. O launcher já
   configura as pastas.

Se você já tem o jogo extraído, é só apontar o launcher para a pasta que tem o `eboot.bin`.

- **Deixe o jogo e a atualização em pastas separadas.** O port lê a atualização por cima do jogo
  sem copiar nada, em qualquer disco, inclusive cartão microSD (exFAT) no ROG Ally ou no Steam Deck.
- **As DLCs (o Necromante) precisam da atualização 1.46 ou mais nova.** A versão 1.00 não tem o
  Necromante. A tela inicial e o instalador de PKG avisam quando faltar a atualização.

## Jogar

Clique em **JOGAR** no launcher, ou pelo terminal:

```bash
SANCTUARY_GAME_DIR=~/Games/PS4/CUSA00243 SANCTUARY_PATCH_DIR=~/Games/PS4/CUSA00243-UPDATE bash run.sh
```

Os saves ficam em `user/savedata/`, com uma cópia de segurança em `user/savedata_backups/` a cada
início. Para levar os saves para outro aparelho (PC, Ally, Deck), copie a pasta `user/savedata/`.

O launcher também funciona só com o controle: **LB / RB** trocam de aba, como as setas do teclado.

## Co-op local (até 4 jogadores)

Ligue mais controles (Xbox, DualSense, DualShock 4, qualquer um que o SDL reconheça). O primeiro é
o jogador 1, junto com o teclado e o mouse. Cada controle novo entra quando você aperta um botão
nele, virando o jogador 2, 3 ou 4 na ordem em que os botões forem apertados. Com o jogo rodando,
aperte o botão de baixo (A no Xbox, ✕ no PlayStation) no controle novo para entrar: o Diablo abre
a criação ou a escolha de herói daquele jogador.

**Perfis de jogador:** no launcher, **Jogo → Jogadores**. Cada perfil tem os próprios saves e o
próprio nome, e você pode criar quantos quiser. Cada controle que o launcher já viu (e o teclado)
recebe o perfil que joga, ou **Perguntar**: o jogador escolhe um perfil (ou cria um novo) no jogo
quando o controle dele entra (com um perfil só, ninguém precisa escolher). Os jogadores entram na ordem em que apertam um botão, e o primeiro é
o jogador 1; assim qualquer um joga sozinho com os próprios heróis, e quem não veio simplesmente
não entra.

## Botões do Xbox no jogo

No launcher: **Controles → Controle → Ícones dos botões no jogo → Xbox** (ou **Igual ao meu
controle**). Os botões do PlayStation nas dicas e no HUD viram os do Xbox (A, B, X, Y, LB, RB, LT,
RT, Menu, Visão). Os arquivos do jogo nunca são alterados.

## Controles

O controle (USB ou Bluetooth) funciona direto. No teclado, as teclas padrão são estas (dá para
mudar no launcher, em **Controles**):

| Tecla | Botão do PS4 |
|---|---|
| W A S D | analógico esquerdo (andar) |
| setas | analógico direito (esquiva) |
| *(nenhuma; escolha em Controles)* | Esquivar: enquanto segura, W A S D fazem o herói rolar em vez de andar |
| Espaço | ✕ |
| Shift esquerdo | ○ |
| botão esquerdo / direito do mouse | □ / △ |
| Q / E | L1 (poção) / R1 |
| R / botão "avançar" do mouse | L2 / R2 |
| Z / X | L3 / R3 |
| 1 2 3 4 | direcional para cima, direita, baixo, esquerda |
| Tab | Options |
| P / Esc | touchpad esquerdo / direito |
| Insert | menu do port (gráficos etc.; não muda) |
| F12 | captura de tela (`user/screenshots/`) |

Sair do jogo pelo menu do próprio jogo: **Menu principal → Sair** (abaixo de *Mais*). O jogo pergunta antes, e um
salvamento em andamento termina antes de fechar (ajuste *Quit Game in Main Menu*, ligado por padrão,
na versão 1.00 e na atualização 1.47). O menu *Mais* deixa de mostrar *Importar jogo salvo*, que precisa da PlayStation Network
e apagaria todos os heróis.

Vídeo *A New Dawn* depois do Ato IV (experimental, desligado por padrão): a versão de console pula o
vídeo de final do Ato IV e vai direto para *The Shadow of Death*, do Ato V. Ligue o ajuste *A New Dawn after
Act IV* em Jogo → Ajustes para ver os dois, nesta ordem. Ainda não foi visto numa campanha inteira.

Nome do herói: ao criar, digite no teclado e aperte Enter (ou ✕ / A no controle).

Nome do jogador (o que o jogo mostra para você, como o nome de usuário do PS4): no launcher, em
**Jogo → Jogador → Nome do jogador**.

## Situação

- Funciona: tela de título, criação de herói, cinemáticas, Ato I, mundo a 60 FPS, salvar e
  continuar, DLCs, áudio, co-op local, troféus, sessões de mais de 20 minutos sem travar. Os atos
  seguintes ainda precisam de relatos: veja **Rumo à 1.0** abaixo.
- Idiomas: os que o seu jogo traz. A versão brasileira tem português e espanhol; a americana tem
  inglês, francês e espanhol. Se o idioma escolhido não existir no jogo, o port usa o português
  (ou o primeiro disponível).
- Taxa de quadros: 30, 60 (padrão do jogo), 90, 120, 200 (o máximo do próprio jogo) ou 240
  (telas de 240 Hz) em **Gráficos › Taxa de quadros**. A velocidade do jogo não muda; acima de 60 depende de o seu PC
  aguentar. De 60 para cima, cada quadro vai para a tela assim que fica pronto, o que combina com
  telas VRR e com o gamescope. Acima de 60 os personagens podem tremer; a opção
  *Movimento suave acima de 60 FPS*, logo abaixo da taxa de quadros (ligada por padrão), corrige isso.
- Temporadas offline: heróis de temporada sem internet (Temporadas 14 a 40, com a Jornada da
  Temporada), os eventos de cada temporada e o Escurecimento de Tristram, na aba **Temporadas** do
  launcher.
- Opções de gráficos menos usadas (resolução dinâmica, MSAA, FXAA, filtragem anisotrópica) ficam
  em **Gráficos › Mais opções**.
- Opcionais na página **Jogo**: cosméticos de edições de outras plataformas (asas, mascote e moldura
  que já estão nos arquivos do PS4), a Mística só a partir do Ato V (ordem da história) e uma seção
  **Trapaças**, desligada por padrão (velocidade +25%, coleta automática, Cubo de Kanai sem gastar
  material, todas as dificuldades, vida e recurso infinitos, sem desgaste, ouro nunca gasto, densidade
  de monstros x2/x3/x5, lendários x2/x5/x10, Nephalem Glory permanente a partir do primeiro orbe).
- Somente offline (sem PSN e sem co-op online).
- Windows 10/11 e Linux (inclusive SteamOS e Steam Deck): jogado pela comunidade em placas NVIDIA,
  AMD e Intel. Cada versão também é testada no Wine antes de sair.
- Tela ultrawide: em Gráficos, escolha a proporção 21:9 ou 32:9 e a resolução (2560x1080, 3440x1440,
  3840x1600 ou 5120x1440); o jogo amplia a visão para os lados.
- Em 720p ou menos, alguns nomes de teclas no HUD somem.

## Rumo à 1.0 e como relatar problemas

A 1.0 sai quando a campanha inteira puder ser jogada no hardware comum sem ajuda. Conte até onde
você jogou, e em qual aparelho, na issue fixada
[Road to 1.0](https://github.com/CaduGimenes/SanctuaryPort/issues/30).

Para um problema, abra uma issue com o modelo de bug. Depois de um travamento, anexe o
`user/last_crash.log` (gravado sozinho). Para o resto, ligue **Avançado → Solução de problemas →
Salvar um log de cada início** (vem desligado, então nada é gravado no disco enquanto você joga),
jogue até acontecer e anexe o `user/last_run.log`. Se for engasgo ou queda de FPS, ligue em vez
disso **Avançado → Solução de problemas → Log detalhado de desempenho** e jogue no mesmo lugar: o
log passa a registrar o ritmo dos quadros, cada quadro lento e a memória de vídeo a cada 5 segundos.

Detalhes técnicos: [docs/DIABLO3.md](docs/DIABLO3.md).
