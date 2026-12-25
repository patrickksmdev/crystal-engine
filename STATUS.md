# crystal-recomp — STATUS

Atualizado em: 2026-12-25

## Visão geral
Recompilação estática x86-64 Linux unificada para a coleção *Final Fantasy I–VI Pixel Remaster* (Switch, Unity 2020.3.37f1 IL2CPP + SDK 14.3.0 + NVN 55.15).
- Diretório do projeto: `/games/crystal-recomp`
- Código da engine: `/games/crystal-recomp/crystal-recomp` (derivado do `EchoRecomp`)
- Base de referência: `EchoRecomp`, `nxnative` (perfis FF V / FF VI), `nxrecomp`, `Switch2RECOMP`
- Binário host atual: `crystal-recomp/build/echo_recomp` (zero código dos jogos)
- Biblioteca recompilada atual (FF VI): `crystal-recomp/build/libecho_game.so` (gerada de `games/ff6/generated/*.c`)
- **Regras:**
  - Nunca copiar/commitar arquivos extraídos dos jogos (`.xci`, `.nsp`, `exefs/`, `romfs/`, `prod.keys`) no repositório.
  - Manter este `STATUS.md` atualizado a cada marco concluído.
  - **Nunca editar manualmente `generated/*.c` para fixes permanentes** — qualquer correção de jump table/hook/code-gen deve ir em `tools/` (`gen.py`, `lifter.py`, `fix_jumptables.py`, etc.) ou `runtime/`.

## Estado atual
- **FF VI (`v458752`, `1.2.1_5`):**
  - **Build host (`echo_recomp`):** compilando limpo (Clang `23.1.7`, `210/210`).
  - **Geração C:** `subsdk0` (`19.984` funções, `95` chunks em 4s) e `main` (`260.938` funções, `753` chunks em 70s).
  - **Jump tables:** **`6.203 / 6.273 (98,9%)`** resolvidas (`3.705` no `gen.py` + `2.498` no `fix_jumptables.py`, apenas `70` restantes).
  - **Instruções não suportadas:** **0** após implementar `ldxp`/`ldaxp`/`stxp`/`stlxp` (50 ocorrências de `exclusive pair / CAS` no FF6 `main`).
  - **Boot no desktop:** **FF VI RODANDO IN-GAME (tela de título, áudio, UI, controle Pro Controller, skip da cena inicial, Narshe e tela de nome funcionando)!**
    - Passa por `nninitStartup` → `subsdk0 DT_INIT` → `main DT_INIT` → `nnMain` → janela SDL2 Vulkan → `AudioOut` 48 kHz stereo → `global-metadata.dat` → `Copyright.png` → `scene_splash` → `font_ja`/`font_en` → sprites/BGM/map scripts → `scene_title` (58,3 fps) → cena inicial (skip OK) → **Narshe** → **nomear personagem (`nn::swkbd`)**!
  - **Exceções C++ (`.eh_frame` + LSDA):** corrigidos os **33.652 trampolins `b imm26`** de landing pad em `tools/eh_instrument.py` (antes caíam em `default: break; return;` vazando `c->sp`) e os **180 tail calls condicionais** sem `eh_pop(&_eh)` em 33 arquivos `main_*.c`.
  - **Input (`runtime/src/hle_nn_hid.c`):** implementados `BindNpadStyleSetUpdateEvent` (sinalizando `Player 1`) e `GetNpadJoyHoldType` — controle Pro Controller funcionando na tela de título e in-game.
  - **Memória (`runtime/src/rt.h`):** `HLE_HEAP` movido para `GUEST_LO + 0x0160000000` com **2,5 GB** (`demand-paged`), resolvendo `HLE_HEAP exhausted` em Narshe.
  - **Teclado virtual (`runtime/src/hle_unity.c`):** implementados `nn::swkbd::{GetRequiredWorkBufferSize,GetRequiredStringBufferSize,InitializeKeyboardConfig,MakePreset,SetInitialText,ShowKeyboard}` (suporta `CRYSTAL_KBD`), resolvendo o loop ao nomear personagens.
  - **Próximo passo:** validar primeira batalha → quick save, limpar/desacoplar os nomes internos (`echo_recomp` → `crystal_recomp`, `NIER_DATA` → `CRYSTAL_DATA`, `GC_push_current_stack` por assinatura/perfil) e portar FF I–V usando os 6 `.xci` separados.
- **Atenção sobre `games/`:** todas as 6 pastas (`games/ff1`..`ff6`) agora têm `exefs/` limpo, mas todas contêm **FF VI `v458752`** (`ff6_bgm_01a_assets_all.bundle`) — quirk conhecido do Ryujinx ao extrair jogos de um `.xci` multi-jogo. Para FF I–V será necessário separar o `.xci` antes de extrair (ou usar `nstool`/`hactoolnet`).

## Inventário dos jogos no workspace
| Jogo | Title ID | Dump atual em `game/` | Build ID `main` | Status `crystal-recomp` |
| --- | --- | --- | --- | --- |
| Final Fantasy I | (a confirmar) | Contém FF VI `v458752` | — | Aguardando dump correto |
| Final Fantasy II | (a confirmar) | Contém FF VI `v458752` | — | Aguardando dump correto |
| Final Fantasy III | (a confirmar) | Contém FF VI `v458752` | — | Aguardando dump correto |
| Final Fantasy IV | (a confirmar) | `exefs/` inválido (`Data/`) | — | Aguardando dump correto |
| Final Fantasy V | `0100AA201415C000` | Contém FF VI `v458752` | — | Aguardando dump correto |
| Final Fantasy VI | `0100AA001415E000` | OK em `game/ff5/` (`v458752`) | `e77331aa7883b5886f853491d38d61ef` | **Em bring-up (`main DT_INIT`)** |

## Principais marcos e correções

### Base da engine e ambiente
- **Derivação do `EchoRecomp`:** copiado para `crystal-recomp/` com hooks hardcoded da UE5/*Final Fantasy Resonance* removidos de `tools/gen.py` e `runtime/src/dispatch.c`.
- **Suporte a diretório gerado por jogo (`CMakeLists.txt`):** adicionado `-DGAME_GENERATED_DIR=...` para isolar `games/<id>/generated/`.
- **Dependências:** `.venv` com `capstone 5.0.9` + `unicorn 2.1.4`; `third_party/` (Eden shader recompiler, `fmt`, `sirit`, `SPIRV-Headers`, `opus`, `boost`) e Dear ImGui `v1.91.9` prontos.

### Correções para Unity 2020.3.37f1 / SDK 14.3.0
- **`nn::mem::StandardAllocator` (`runtime/src/hle_libc.c`):** implementados os 7 símbolos importados pelo `main` (`C1Ev`, `Initialize`, `Allocate(size)`, `Allocate(size, align)`, `Reallocate`, `Free`, `GetAllocatableSize`) sobre o `guest_alloc`/`guest_realloc`. Corrigiu SIGSEGV em `0x80` durante `main DT_INIT`.
- **Jump tables encadeadas (`tools/fix_jumptables.py`):** corrigido `re_tail.search(line)` → `re_tail.finditer(line)` para indexar todos os `return f_*(c);` presentes na mesma linha de `switch (c->pc)`. Corrigiu o `unknown target 0x71014f9c68` (`nnMain+0x1b3ef8`) durante `main DT_INIT`.
- **Exceções C++ Itanium ABI (`tools/eh_parse.py`, `tools/eh_instrument.py`, `runtime/src/hle_eh.{h,c}`):** unwinder baseado em `.eh_frame` + `.gcc_except_table` (LSDA). Parseou `224.742` FDEs (`4.768` com landing pads), gerou `main_eh.c` (`46.441` call sites) e instrumentou `3.564` funções (`54.033` call sites em `285` arquivos) com zero overhead nos outros `97,9%` do código. Validado em `FF6`: superou `OperationCanceledException` e chegou a `scene_title_scenes_all.bundle`.
- **`HLE_HEAP_SIZE` (`runtime/src/rt.h`):** expandido para **480 MB** (`0x1E000000`) para acomodar Addressables, fontes, sprites e BGM do FF6.
- **Boehm GC stack scan (`runtime/src/hle_nn_os.c`, `runtime/src/dispatch.c`):** adicionado `hle_nn_os_stack_top()` cobrindo `GUEST_STACK_BASE` e todos os `GuestThread`, e ajustado o topo do scan em `GC_push_current_stack` (`0x71010fab80`) — eliminou o `ArgumentException` do `RegexWriter` e a coleta prematura de objetos vivos. (Tornar genérico por assinatura/perfil na próxima etapa.)
- **`nn::os` thread suspend/context (`runtime/src/hle_nn_os.c`):** implementados `SuspendThread`, `ResumeThread`, `GetThreadSuspendCount` e `GetThreadContext` (preenchendo `x0..x30`, `sp`, `pc` a partir de `gt->cpu`).
- **`runtime/src/hle_unity.c` (novo):** `pthread_key_*` (`create`/`delete`/`getspecific`/`setspecific`), `nn::os::Semaphore` (7 símbolos), `nn::os::detail::InternalCriticalSectionImplByHorizon` (mutex recursivo via hash table), `nn::fs::IsMounted`, `nn::os::GetCurrentStackInfo`, `nn::os::GetSystemTickOrdered`, `nn::diag::detail::AbortImpl` (com log de mensagem), `_setjmp`/`setjmp` (salva `x19..x30` e `sp` no `jmp_buf` para o Boehm GC), `libc++ std::__1::basic_string<char>` (20 overloads SSO + `operator+` + `__grow_by`, alocado em `HLE_HEAP` via `hle_guest_alloc`), `std::__1::__sort<int>`, `strlcpy`, `bsearch`, `tolower`, `isspace`, `sscanf`, `time`, `log2f`, e `fopen`/`fclose`/`fread`/`fgets`/`fseek`/`ftell` mapeando `rom:/` → `romfs/`.
- **`nn::pl` shared font (`runtime/src/hle_unity.c`):** implementados `GetSharedFontLoadState` (retorna `1` = `LoadState_Loaded`), `GetSharedFontAddress` e `GetSharedFontSize` carregando `NotoSans-Regular.ttf` / `DejaVuSans.ttf` do sistema para `HLE_HEAP` (com fallback zerado de 64 KB). Corrigiu o loop infinito em `nanosleep(100ms)` / tela preta após o logo no desktop!
- **`memalign` / `strpbrk` (`runtime/src/hle_libc.c`):** adicionados sobre `guest_alloc` e libc.
- **`nn::os::CreateThread(...mii)` (`runtime/src/hle_nn_os.c`):** alias para `hle_nn_os_create_thread` (permitiu iniciar `NetworkInterfaceWrapper`, `Loading.PreloadManager` e `UnityGfxDeviceWorker`).
- **Pares exclusivos 64/128-bit (`tools/lifter.py`, `runtime/src/cpu.h`):** implementado suporte a `ldxp`/`ldaxp`/`stxp`/`stlxp` (32 e 64 bits via `lock cmpxchg16b` no x86-64). Removeu todas as **50** ocorrências de `exclusive pair / CAS` do FF6 `main` (corrigindo `guest udf/trap at 0x710194b9d8`).

## Metas e marcos

### M0 — Viabilidade e estruturação
- [x] Avaliar viabilidade usando `nxnative`, `EchoRecomp`, `nxrecomp` e `Switch2RECOMP`.
- [x] Confirmar stack Unity 2020.3.37f1 + SDK 14.3.0 + NVN 55.15.
- [x] Preparar ambiente Python (`.venv` com `capstone`, `unicorn`).

### M1 — Extração e inventário dos 6 jogos
- [x] Validar `exefs/` + `romfs/` do FF VI `v458752` (`main`/`subsdk0`/`sdk` conferidos).
- [ ] Re-extrair corretamente FF I–V (e mover FF VI para `game/ff6/` com `exefs/` limpo).

### M2 — Engine base desacoplada (`crystal-recomp`)
- [x] Derivar `EchoRecomp` para `crystal-recomp/` e remover hooks hardcoded da UE5.
- [x] Parametrizar `GAME_GENERATED_DIR` no `CMakeLists.txt`.
- [x] Compilar `build/echo_recomp` limpo no Linux x86-64.
- [ ] Renomear targets/paths internos (`echo_recomp` → `crystal_recomp`, `NIER_DATA` → `CRYSTAL_DATA`) e adicionar seletor de perfis por `build_id`.

### M3 — Primeiro jogo bootando e jogável (FF VI `v458752`)
- [x] Gerar C (`subsdk0` + `main`), resolver jump tables (`98,9%`) e compilar `libecho_game.so`.
- [x] Avançar além de `nninitStartup` e `subsdk0 DT_INIT` dentro de `main DT_INIT`.
- [x] Concluir `main DT_INIT`, entrar em `nnMain`, abrir `AudioOut` 48 kHz, desenhar via NVN-over-Vulkan (intervalo 1 / 60 fps) e carregar `Copyright.png`, `scene_splash`, fontes, sprites e BGM.
- [x] Implementar unwind de exceções C++ (`__cxa_throw` / `.eh_frame` LSDA), resolver 33.652 trampolins de landing pad e corrigir 180 tail calls sem `eh_pop`.
- [x] Tela de título renderizando no desktop com áudio, UI correta e controle (Pro Controller via `BindNpadStyleSetUpdateEvent`).
- [x] Corrigir corrida multi-thread do Boehm GC (`hle_nn_os_gc_mark_other_threads` varrendo pilhas e registradores de todas as threads).
- [ ] Validar in-game: skip da cena inicial → Narshe → primeira batalha → quick save.
- [ ] Validar `depth_mode zero` e estabilidade longa.

### M4 — Expansão para todos os 6 jogos
- [ ] FF I, FF II, FF III, FF IV, FF V, FF VI jogáveis na mesma engine.

### M5 — Polimento, QoL e distribuição
- [ ] Launcher unificado com biblioteca dos 6 jogos + build incremental por jogo.
- [ ] LayeredFS mods por jogo e overlay `F1`.
- [ ] AppImage / CI.

## Comandos úteis
```bash
# Compilar host + gamelib FF6
cmake --build /games/crystal-recomp/crystal-recomp/build -j$(nproc)

# Testar boot headless do FF6 (usando o dump limpo em game/ff5)
SDL_VIDEODRIVER=dummy NIER_DATA=/tmp/crystal_ff6_data \
  /games/crystal-recomp/crystal-recomp/build/echo_recomp --game /games/crystal-recomp/game/ff5
```
