# crystal-engine — STATUS

Atualizado em: 2026-12-27 (pronto para release `v0.6.0`)

## Visão geral
Engine unificada de recompilação estática x86-64 Linux para a coleção *Final Fantasy I–VI Pixel Remaster* (Switch, Unity 2020.3.37f1 IL2CPP + SDK 14.3.0 + NVN 55.15), projetada para evoluir para uma base genérica.
- Diretório do projeto: `/games/crystal-recomp`
- Código da engine: `/games/crystal-recomp/crystal-recomp` (derivado do `EchoRecomp`)
- Base de referência: `EchoRecomp`, `nxnative` (perfis FF V / FF VI), `nxrecomp`, `Switch2RECOMP`
- Binário host atual: `crystal-recomp/build/crystal_engine` (zero código dos jogos)
- Bibliotecas recompiladas por jogo:
  - FF VI: `crystal-recomp/build/libcrystal_game.so` (symlink para `libecho_game.so`)
  - FF V: `crystal-recomp/games/ff5/libcrystal_game.so`
- **Regras:**
  - Nunca copiar/commitar arquivos extraídos dos jogos (`.xci`, `.nsp`, `exefs/`, `romfs/`, `prod.keys`) no repositório.
  - Manter este `STATUS.md` atualizado a cada marco concluído.
  - **Nunca editar manualmente `generated/*.c` para fixes permanentes** — qualquer correção de jump table/hook/code-gen deve ir em `tools/` (`gen.py`, `lifter.py`, `fix_jumptables.py`, etc.) ou `runtime/`.

## Estado atual
- **Engine (`crystal-engine`):**
  - Renomeada de `echo_recomp` / `crystal-recomp` para **`crystal_engine`** (`CRYSTAL_DATA`, `CRYSTAL_GAME_LIB`, `libcrystal_game.so`).
  - **Perfis por `build_id` (`runtime/src/game_profile.{h,c}`):** todos os 6 jogos registrados com seus `build_id` reais e endereços do Boehm GC (`gc_push_current_stack`, `gc_heap_lo_ptr`, `gc_heap_hi_ptr`, `gc_mark_fn`) extraídos automaticamente pela mesma assinatura de 24 bytes.
  - **Launcher multi-jogo (`--launcher`, `runtime/src/launcher.cpp`):** lista os 6 jogos com status (`READY`, `LIFTED`, `DUMPED`, `MISSING`), validação de `build_id`, botão **PLAY** e pipeline completo de compilação em background (incluindo 2 passadas do `fix_jumptables.py`).
  - **Menu overlay `F1` (`runtime/src/nnsdk/nvn/menu.{h,cpp}`):** limpo para `CRYSTAL-ENGINE` (abas **Video**, **Audio** e **Mods**; removidas opções específicas de UE5/FF Resonance e `Unlock 60 FPS`).
- **FF VI (`0100AA001415E000`, `v393216`, `1.2.1`):** **Jogável no desktop!**
  - Tela de título, áudio, UI, controle Pro Controller, skip da abertura, Narshe e nomeação de personagens (`nn::swkbd`) funcionando.
  - Geração C: `subsdk0` (`19.984` funções, `95` chunks) e `main` (`260.938` funções, `753` chunks).
  - Jump tables: `6.203 / 6.273 (98,9%)`.
  - Próximo passo: validar primeira batalha → quick save → estabilidade longa.
- **FF V (`0100AA201415C000`):** **Rodando in-game no desktop!**
  - Bootou de primeira após `fix_jumptables.py` em 2 passadas (`2.451 / 2.521`) e perfil Boehm GC no `game_profile.c` (nenhuma alteração específica de jogo no runtime!).
  - Geração C: `subsdk0` (`19.984` funções, `95` chunks, `3s`) e `main` (`250.810` funções, `721` chunks, `43s`).
  - `eh_instrument.py`: `31.997` trampolins resolvidos, `44.089` call sites em `main_eh.c`.
  - `games/ff5/libcrystal_game.so`: `284 MB`, compilado em `3m13s` com `clang`.

## Inventário dos jogos no workspace
| Jogo | Title ID | Pasta | Build ID `main` | GC Hook | Status `crystal-engine` |
| --- | --- | --- | --- | --- | --- |
| Final Fantasy I | `01000EA014150000` | `games/ff1/` | `6b0bd4f481c4114952b2702defc18bcd` | `0x71010f0a90` | **Rodando in-game** |
| Final Fantasy II | `01006B7014156000` | `games/ff2/` | `c3e3f12d5c46367da151be3710fe2b84` | `0x71010f0930` | **Rodando in-game** |
| Final Fantasy III | `01002E2014158000` | `games/ff3/` | `a2fd98846a80b5918dab52822ad807ae` | `0x71010f0a20` | **Rodando in-game (`swkbd` OK)** |
| Final Fantasy IV | `01004B301415A000` | `games/ff4/` | `820f132913929855e52b88c24d6aef22` | `0x71010f2d00` | **Jogável (intro → Baron Castle / mapa-múndi)** |
| Final Fantasy V | `0100AA201415C000` | `games/ff5/` | `398e519cea82a9bd850888b1b04fccbc` | `0x71010f20c0` | **Jogável (até Cristal do Vento / jobs)** |
| Final Fantasy VI | `0100AA001415E000` | `games/ff6/` | `e77331aa7883b5886f853491d38d61ef` | `0x71010fab80` | **Jogável (saída de Narshe / mapa-múndi)** |

## Principais marcos e correções

### Base da engine e ambiente
- **Derivação do `EchoRecomp`:** copiado e renomeado para `crystal-engine` com hooks hardcoded da UE5/*Final Fantasy Resonance* removidos.
- **Suporte a múltiplos jogos (`game_profile.{h,c}` + `gamelib.c` + `launcher.cpp`):** registro central por `build_id` e carregamento dinâmico via `CRYSTAL_GAME_LIB`.
- **Dependências:** `.venv` com `capstone 5.0.9` + `unicorn 2.1.4`; `third_party/` (Eden shader recompiler, `fmt`, `sirit`, `SPIRV-Headers`, `opus`, `boost`) e Dear ImGui `v1.91.9` prontos.

### Correções para Unity 2020.3.37f1 / SDK 14.3.0
- **`nn::mem::StandardAllocator` (`runtime/src/hle_libc.c`):** 7 símbolos implementados sobre `guest_alloc`/`guest_realloc`.
- **Jump tables encadeadas (`tools/fix_jumptables.py`):** `re_tail.finditer(line)` e **2 passadas** no launcher/pipeline para resolver `br` que dependem de arestas `switch (c->pc)` criadas na 1ª passada (necessário no FF V em `0x71014d5260`).
- **Exceções C++ Itanium ABI (`tools/eh_parse.py`, `tools/eh_instrument.py`, `runtime/src/hle_eh.{h,c}`):** unwinder `.eh_frame` + LSDA com resolução de trampolins `b imm26` e correção de `musttail` condicionais sem `eh_pop(&_eh)`.
- **`HLE_HEAP` (`runtime/src/rt.h`):** movido para `GUEST_LO + 0x0160000000` com **2,5 GB** (`demand-paged`).
- **Boehm GC multi-thread (`runtime/src/hle_nn_os.c`, `runtime/src/dispatch.c`, `runtime/src/game_profile.c`):** `hle_nn_os_stack_top()` + `hle_nn_os_gc_mark_other_threads()` ativados via `g_game_profile` para todos os 6 jogos.
- **HLE Unity / SDK (`runtime/src/hle_unity.c`, `runtime/src/hle_nn_hid.c`):** `pthread_key_*`, `Semaphore`, mutex recursivo, `nn::pl` shared font, `std::__1::basic_string<char>`, `bsearch`, `strlcpy`, `log10f`, `nn::swkbd` (nomeação de personagens), `BindNpadStyleSetUpdateEvent` e `GetNpadJoyHoldType`.
- **Pares exclusivos 64/128-bit (`tools/lifter.py`, `runtime/src/cpu.h`):** `ldxp`/`ldaxp`/`stxp`/`stlxp` via `lock cmpxchg16b`.
- **Saves isolados por jogo (`runtime/src/hle_nn_fs.c`):** `$CRYSTAL_DATA/saves/<game_id>/` para evitar colisão entre os 6 jogos (commit `62a8601`).
- **Z-fighting de portas (`runtime/src/nnsdk/nvn/{commands.h,cmdbuf.cpp,executor.cpp}`):** implementado `nvnCommandBufferSetPolygonOffsetClamp` via `VK_DYNAMIC_STATE_DEPTH_BIAS` / `vkCmdSetDepthBias` quando `PolygonState::offset_enables != 0` (commit `7c7259d`). Corrigiu o flicker das portas maiores em Baron Castle (FF IV) e Narshe (FF VI).

## Metas e marcos

### M0 — Viabilidade e estruturação
- [x] Avaliar viabilidade usando `nxnative`, `EchoRecomp`, `nxrecomp` e `Switch2RECOMP`.
- [x] Confirmar stack Unity 2020.3.37f1 + SDK 14.3.0 + NVN 55.15.
- [x] Preparar ambiente Python (`.venv` com `capstone`, `unicorn`).

### M1 — Extração e inventário dos 6 jogos
- [x] Extrair e validar `exefs/` + `romfs/` + `build_id` de todos os 6 jogos (`games/ff1/`–`games/ff6/`).

### M2 — Engine base desacoplada (`crystal-engine`)
- [x] Derivar `EchoRecomp` e renomear para `crystal-engine` (`CRYSTAL_DATA`, `CRYSTAL_GAME_LIB`, `libcrystal_game.so`).
- [x] Registro de perfis por `build_id` (`game_profile.{h,c}`) com endereços do Boehm GC para os 6 jogos.
- [x] Limpar menu overlay `F1` (Video, Audio, Mods).
- [x] Evoluir `HLE_HEAP` de bump allocator para free-list segregada por tamanho (O(1), reutiliza blocos em `free`/`delete`/`StandardAllocator::Free`).

### M3 — Primeiro jogo bootando e jogável (FF VI `v393216`)
- [x] Geração C, jump tables (`98,9%`), EH trampolins + `musttail`, `libcrystal_game.so`.
- [x] Tela de título com áudio, UI, controle Pro Controller, skip da abertura, Narshe e nomeação de personagens.
- [ ] Validar primeira batalha → quick save → estabilidade longa.

### M4 — Expansão para todos os 6 jogos
- [x] Final Fantasy I (rodando in-game!)
- [x] Final Fantasy II (rodando in-game!)
- [x] Final Fantasy III (rodando in-game + `nn::swkbd` interativo OK!)
- [x] Final Fantasy IV (rodando in-game — Castelo de Baron!)
- [x] Final Fantasy V (bootando e rodando in-game!)
- [x] Final Fantasy VI (jogável até Narshe)

### M5 — Polimento, QoL e distribuição
- [x] Launcher unificado (`--launcher`) com biblioteca dos 6 jogos e build pipeline por jogo.
- [ ] LayeredFS mods por jogo e input interativo ImGui para `nn::swkbd`.
- [x] Corrigir flicker das portas (ex.: Narshe no FF VI, Castelo de Baron no FF IV):
  - Causa raiz: `BufferCache::get()` em `runtime/src/nnsdk/nvn/executor.cpp` usava `range_hash()`, que acima de 16 KB amostra apenas 64 bytes a cada 2048 bytes (~3% do buffer). Os vertex buffers do tilemap (44 KB e 175 KB) tinham os quads da porta/lareira fora dos bytes amostrados, fazendo o cache devolver cópias antigas da arena.
  - Correção: trocado `range_hash(src, size)` por `overlay_hash(src, size)` (hash completo até 256 KB). Validado em 2 sessões.
- [x] AppImage / CI (`v0.1.5` publicada e limpa no VirusTotal; `v0.1.6` com `opens: "game"` e nome padronizado).
- [x] Port do `ui_theme.h` do `EchoRecomp`, menu F1 reformulado, fontes TTF no launcher e `SendVibrationValue` (`SDL_GameControllerRumble`) — comitados na `main` (`901f297`, `0ad8185`), prontos para `v0.1.7`.
- [x] **Mods opcionais FF V (via interposição ELF em `runtime/src/dispatch.c`, `F1 → Mods`, desligados por padrão):**
  - Passivas de job mestre em qualquer job (`ff5_master_passives`, commit `f80fbd7`).
  - Bônus de status de job mestre em qualquer job (`ff5_master_stats`, commit `f80fbd7`).
  - Permitir todos os equipamentos em qualquer job (`ff5_all_equip`, commit `f80fbd7`).
  - **Free Command Slots** — `Atacar` fixo + 3 slots livres com `Itens` (`876`) selecionável na lista e check nativo quando equipado (`ff5_free_commands`, commit `16035a3`). Hack temporário de 100 ABP removido (`bb574b0`).
- [x] **Barras de ATB nos inimigos (FF IV / V / VI, `F1 → Mods` → `Show Enemy ATB Bars`, desligado por padrão):**
  - Snapshot *thread-safe* na *game thread* via `BattleProgressATB::Update` (FF IV/V) e `BattleProgressATBFF6::Update` (FF VI), projeção pela câmera `"CameraBattle"` usando `pixelWidth`/`pixelHeight` (`384x216`) e renderização ImGui em *world-space* com cores para carregando/pronto/conjurando (`5140add`, `07d201b`).
  - Oculta automaticamente a barra quando o inimigo morre (`CurrentHP <= 0`, `00db4c0`). Validado in-game nos 3 jogos.
- [x] **Barras de HP dos inimigos + números `HP / MaxHP` (FF I–VI, `F1 → Mods` → `Show Enemy HP Bars` / `Show Enemy HP Numbers`, desligados por padrão):**
  - FF IV–VI compartilham o snapshot de ATB (`2e48e9d`); FF I–III usam `BattleStatusControlInfo` (`+0x18`) + `BattleProgressTurn::Update` pela mesma `"CameraBattle"` (ocultando moldura de ATB em jogos por turno). Validado in-game em todos os 6 jogos.
- [x] **Multiplicadores globais EXP / Gil / PH (FF I–VI, `F1 → Mods` → `REWARD MULTIPLIERS`):**
  - Hooks em `Last.Management.CheatSettingsClient::GetResultExp/Gil/Abp` com seletores `0x`, `0.5x`, `1x`, `2x`, `4x`, `8x` (`bd15a5f`). Validado in-game.
- [x] **Turbo unificado na aba `Mods` + `Auto-Turbo in Battle` (FF I–VI):**
  - Card `TURBO MODE` movido da aba `Video` para `Mods`, agrupado com `Auto-Turbo in Battle` via `BattleProgressATB::Update`/`Clear` (FF IV–VI) e `BattleProgressTurn::Update`/`Clear` (FF I–III) (`975ae47`, `55ff4e1`). Validado in-game.
- [x] **`Require Libra (Scan)` + `Also Reveal Bestiary Monsters` (FF II–VI, `F1 → Mods` → `BATTLE UI OVERLAYS`, desligados por padrão):**
  - Hook em `ScanBattleFunction::AddHpMessageId` (`targetUnitData` em `+0x90` FF2, `+0x80` FF3, `+0x78` FF4/FF6, `+0x88` FF5) que mantém barra/números de HP, Weaknesses e Steal/Drop ocultos até o jogador lançar `Libra`/`Scan`/`Analyze` naquele tipo de monstro durante a batalha (`66ae559`). Posicionado no nível principal do card `BATTLE UI OVERLAYS` (fora do submenu de HP).
  - Toggle separado `Also Reveal Bestiary Monsters` via `PictureBookClient::GetPictureBooks` (`IsRelease = +0x20`, `GroupMonsters = +0x28`), liberando automaticamente inimigos já registrados no Bestiário enquanto mantém inéditos/bosses ocultos até usar `Libra` (`53e217b`). Validado in-game em FF IV–VI; expandido para FF II e FF III.
- [x] **Fraquezas elementais nos inimigos (FF I–VI, `F1 → Mods` → `Show Enemy Weaknesses`, desligado por padrão):**
  - Lê `ConfirmedResistanceAttributeList()` (`Dictionary<AttributeType, ResistanceAttributeType>`) via vtable (`+0x348` FF1/FF2/FF3/FF4/FF6, `+0x358` FF5) e renderiza tags coloridas individuais por elemento abaixo da barra de ATB/HP, respeitando `Require Libra` / Bestiário em FF IV–VI (`5659cb8`). Validado in-game em FF IV–VI.
- [x] **`Always Drop Items (100%)` (FF I–VI, `F1 → Mods` → `REWARD MULTIPLIERS`, desligado por padrão):**
  - Hooks em `Monster::get_DropRate` (força `100%` quando `> 0`) e em `BattleItemDropPlug::LotIndividualDropItem` (se o sorteio ponderado cair em slot vazio `contentId == 0`, usa o primeiro slot não-vazio em `DropContentId1..8`) (`78e918e`, `e25bde1`). Validado in-game em FF IV, V e VI.
- [x] **`Always Steal (100%)` (FF III–VI, `F1 → Mods` → `REWARD MULTIPLIERS`, desligado por padrão):**
  - Hook em `BattleFunction52*::StealItem` (forçando `isSuccess = true` em `x0`/`x1`), em `BattleBaseFunction::IsMiss` (`vtable+0x1c8`: FF3 `0x7103007710`, FF4 `0x7102980500`, FF5 `0x7102ae92a0`, retornando `0` dentro de `StealItem`) e retornando `0` em `UnityEngine.Random::Range(int, int)` apenas dentro de `StealItem` (prioriza roubo raro quando disponível) (`933a7a1`, `51a8f72`, `599f9c1`). Validado in-game em FF V e FF VI; exibido com tag `[Experimental]` no menu de FF III e FF IV.
- [x] **Overlay de Steal / Drop nos inimigos (FF I–VI, `F1 → Mods` → `Show Enemy Drop` / `Show Enemy Steal / Drop`, desligado por padrão):**
  - Lê `StealContentId1..2` (`arr + 0x100`, FF III–VI), todos os `DropContentId1..8` distintos (`arr + 0xc0`, até 4), `DropRate` e os **8 pesos globais** de slot usados por `LotIndividualDropItem` (inicializando tokens IL2CPP `0xa000...` via `il2cpp_codegen_initialize_runtime_metadata`), resolve o nome localizado via `MasterManager::GetData<Content>` + `MessageManager::GetMessage` (removendo tags `<IC_...>` e com cache de 256 entradas) e renderiza `S: <item1> / <item2>` (FF III–VI) e `D: <item> (<%>)` abaixo do inimigo em batalha (incluindo `<1%`, respeitando `Require Libra` e `Always Drop`). **Validado in-game em FF I–VI (`5011e6b`).**
- [x] **Indicador de Blue Magic / Lore nos inimigos (FF V / VI, `F1 → Mods` → `Show Blue Magic Indicator` / `Show Lore (Strago) Indicator`, desligado por padrão):**
  - Máscaras exatas por monstro (`runtime/src/blue_magic_data.h`) extraídas de `master_assets_all.bundle` (`ability.csv`, `type_id=504`, `ability_random_group.csv`) + `monster_ai_assets_all.bundle` (`sc_ai_*.json`). Compara com as habilidades já aprendidas pelo grupo (`UserDataManager::get_OwnedCharacterList`) e desenha um **ícone de losango compacto** ao lado esquerdo da barra de HP/ATB: **azul brilhante** quando falta aprender e **cinza** quando já aprendeu todas daquele inimigo (`ed2c0c1`).
- [x] **Configurações de mods separadas por jogo (`runtime/src/nnsdk/nvn/menu.cpp`):**
  - Vídeo/Áudio/Turbo global ficam em `$CRYSTAL_DATA/crystal_settings.ini`; todos os mods/overlays/multiplicadores ficam isolados em `$CRYSTAL_DATA/crystal_settings_<game_id>.ini` (migrando automaticamente na 1ª leitura se o arquivo por jogo ainda não existir).
- [x] **`Skip Intro Logos` (FF I–VI, `F1 → Mods` → `TURBO MODE`, desligado por padrão, global):**
  - Hook em `Last.UI.SplashController::InitializePlaySplash` nos 6 jogos zerando `SplashLogoDatas->isEnableImage` (`+0x18`) e `isFade` (`+0x19`) diretamente (pois o IL2CPP faz inline da leitura dos campos). Pula a exibição e espera das logos da Square Enix/copyright sem alterar `SetupOptimizedMasterData()` nem a transição para a tela de título.
- [x] **Mini-overlay de contador de baús por área (FF I–VI, `F1 → Mods` → `UI OVERLAYS` → `Show Area Chest Counter`, desligado por padrão, commit `3f66e47`):**
  - Dados estáticos em `runtime/src/treasure_data.h` gerados por `tools/gen_treasure_data.py` a partir de `treasure_box.csv` e `area.csv` do `master_assets_all.bundle` (FF1: 249, FF2: 234, FF3: 431, FF4: 400, FF5: 280, FF6: 271; `type=1` baús e `type=2` itens escondidos).
  - Hooks em `UserDataManager::get_CurrentAreaId` (throttle 250 ms) e `UserDataManager::UpdateOpenChestCount` (atualização imediata), lendo as flags reais do save via `MapUIManager::GetTreasureFlag(flag)` (sem arquivo separado).
  - Resolve o nome localizado da área via `MasterManager::GetData<Area>` (`area_get_data_mi_slot`) + `MessageManager::GetMessage()` com cache de até 96 áreas.
  - Mini-overlay discreto no canto superior esquerdo fora da batalha (`Chests: X/Y` e `Hidden: X/Y` quando houver itens escondidos; fica verde ao completar). Card `BATTLE UI OVERLAYS` renomeado para **`UI OVERLAYS`** e removidas tags `Restart` de `TURBO MODE`, `REWARD MULTIPLIERS` e `UI OVERLAYS`. Validado in-game.
- [x] **LayeredFS por jogo (`runtime/src/hle_nn_fs.c`, `runtime/src/nnsdk/nvn/menu.cpp`):**
  - `disabled_mods.txt` isolado por jogo (`<g_mods_dir>/disabled_mods.txt`, com fallback de leitura do legado `$NIER_DATA/disabled_mods.txt`).
  - Criação recursiva de diretórios (`mkdir_p`) para `saves/<game_id>` e `mods/<game_id>`, e proteção contra path traversal (`..`) em `resolve_rom_path`.
  - Contador de arquivos carregados por mod (`hit_count`) e botão `Open Folder` (`xdg-open`) no card `LAYEREDFS MODS` do menu `F1`.
  - Detecção *case-insensitive* de `romfs/` (`RomFS/`, `ROMFS/`, etc.) em `scan_mods_locked()` — **validado in-game com mod real (`SNES Sprites` no FF VI).**
- [x] **Mini-overlay de Bestiário por área / mapa-múndi (FF I–VI, `F1 → Mods` → `UI OVERLAYS` → `Show Area Bestiary Counter`, desligado por padrão):**
  - Dados estáticos em `runtime/src/bestiary_data.h` gerados por `tools/gen_bestiary_data.py` a partir das tabelas reais de encontro do `master_assets_all.bundle` (`map.csv`, `encount_area_grid.csv`, `monster_set.csv`, `monster_party.csv` ∩ `picture_book.csv`).
  - Separa `k_<g>_bestiary_maps` (chave `CurrentMapId` em `udm + 0x80` — separa os mapas-múndi individuais em FF4/FF5/FF6!) e `k_<g>_bestiary_areas` (chave `CurrentAreaId` em `udm + 0x7c` — união dos encontros aleatórios da dungeon, cobrindo áreas divididas como `area=81` no FF5).
  - Reaproveita `PictureBookClient::GetPictureBooks` via `ff_bestiary_collect_released()` e atualiza em `ff_udm_area_id_hook` (throttle 500 ms) e `ff_udm_update_chest_hook` (imediato), com invalidação ao sair de batalha (`ff_scanned_clear`).
  - Exibe `Bestiary: X/Y` no mesmo mini-overlay dos baús (roxo enquanto falta monstro, verde ao completar). Validado in-game.
- [x] **Ícones vetoriais de status ativos / buffs e debuffs nos inimigos (FF I–VI, `F1 → Mods` → `UI OVERLAYS` → `Show Enemy Status Icons`, desligado por padrão):**
  - Lê `ConfirmedConditionList()` via vtable (`weak_vtable_off - 0x20` em todos os 6 jogos) nos snapshots **ATB (FF IV–VI)** e **Turn (FF I–III)**, extraindo `condition_type` / `system_type` de `MasterData<Condition>`.
  - Desenha ícones vetoriais descritivos em `ImDrawList` (`draw_status_icon()` em `menu.cpp`) com fundo circular translúcido logo abaixo da barra de HP/ATB (Poison, Blind, Silence, Sleep, Paralysis, Stop, Slow, Petrify, Confuse, Berserk, Toad, Mini, Old, Zombie, Haste, Protect, Shell, Reflect, Regen, Blink). Validado in-game.
- [x] **Controle de taxa de encontros (`0.5x / 1x / 2x / 4x`, FF I–VI, `F1 → Mods` → `CHEATS` → `Encounter Rate`):**
  - Hook em `EncounterLot::CheckEncount` nos 6 jogos (endereços extraídos via `global-metadata.dat` + `.rela.dyn`), escalando a variação de `move_count` em ponto fixo ×100 (`lot + 0x28` em FF1–FF5, `lot + 0x38` em FF6) com acumulador fracionário e respeitando o toggle nativo `EncounterLot::enable` (`+0x18` / `+0x28`). Validado in-game nos 6 jogos.
- [x] **Shaders de pós-processamento Vulkan (`F1 → Video` → `Post-Process Shader` + `Shader Intensity`):**
  - Pass full-screen em `runtime/src/nnsdk/nvn/postprocess.{h,cpp}` com SPIR-V embutido (`postprocess_spv.h`, compilado de `postprocess.{vert,frag}`), aplicado logo após `blit_to_swapchain` e antes de `touch`/`hud`/`menu::record()` (overlays e menu `F1` permanecem 100% nítidos).
  - Presets: `Off`, `Sharp Bilinear`, `CRT Scanlines` e `Warm LCD`, persistidos em `crystal_settings.ini`. Validado in-game.
- [x] **Modularização dos hooks/UI específicos de FF I–VI (`runtime/src/plugins/ff_pr/`, commit `bd1008f`):**
  - Extraídos os 95 hooks PLT/GOT (`f_71...`) de `runtime/src/dispatch.c` (`2.225 → 170` linhas) para `runtime/src/plugins/ff_pr/ff_pr_hooks.c`.
  - Extraídos o estado/INI por jogo, cards `CHEATS`/`UI OVERLAYS`/`FF V GAMEPLAY MODS` e overlays de batalha/área de `runtime/src/nnsdk/nvn/menu.cpp` (`2.363 → 1.428` linhas) para `runtime/src/plugins/ff_pr/ff_pr_ui.{h,cpp}`. Validado in-game nos 6 jogos.
- [x] **Smoke test headless para FF I–VI (`tools/smoke_test.py`):**
  - Booteia cada jogo com `CRYSTAL_DATA` temporário isolado e drivers SDL `dummy` (vídeo/áudio), verifica ausência de `FATAL:`/crashes, inicialização Vulkan/NVN, `AudioOut`, bundles carregados e NVN draws.
  - Última execução (`10s`/jogo): **6/6 PASS** (FF1: `219`, FF2: `263`, FF3: `358`, FF4: `379`, FF5: `949`, FF6: `374` bundles; `12` draws logados em todos).
- [x] **Backup automático rotativo de saves (`runtime/src/hle_nn_fs.c`, `runtime/src/launcher.cpp`):**
  - Em `nn::fs::Commit`, copia os arquivos regulares de `$CRYSTAL_DATA/saves/<game_id>/` para `backups/YYYYMMDD_HHMMSS/` (debounce `5s`, mantém os últimos `5` snapshots, sempre retorna `RES_OK`).
  - Botão `Backups` e modal `Restore Save Backup` no Launcher (lista snapshots do mais recente ao mais antigo e cria snapshot de segurança `*_pre_restore/` antes de restaurar). Validado in-game no FF VI.
- [x] **Aba `Input`, hotkey configurável do menu `F1` e navegação completa por controle (`menu.{h,cpp}`, `hle_nn_hid.c`, `ui_theme.h`, `ff_pr_ui.cpp`):**
  - Abas agora: `Video | Audio | Input | Mods | Cheats` (`L/R` cicla entre abas; `B` fecha quando não há popup/edição ativa).
  - Nova opção `Menu Hotkey` (`Disabled`, `Back + Start`, `Guide / Home`, `L3 + R3`, persistida em `crystal_settings.ini`) agrupada com `Turbo Hotkey` na aba `Input`.
  - Corrigida navegação 2D no ImGui `1.91.9`: `ImGuiButtonFlags_EnableNav` nos toggles (`InvisibleButton`), `ImGuiChildFlags_NavFlattened` nos cards, ajuste direto de sliders com `◀/▶` (5%), ponte bidirecional entre `##content` e `Restart`/`Close`, foco automático no primeiro item ao abrir/trocar de aba e highlight unificado em azul claro (`ImGuiCol_NavCursor`). Validado in-game.
- [x] **Remapeamento de botões e teclas (`runtime/src/hle_nn_hid.c`, `runtime/src/nnsdk/nvn/menu.cpp`):**
  - Card `BUTTON REMAPPING` na aba `Input` para os 16 botões do Switch (`A/B/X/Y`, `L3/R3`, `L/R`, `ZL/ZR`, `Plus/Minus`, `D-Pad`), com captura interativa (`Esc` cancels), botão `Reset Defaults`, suporte a `LT/ZR` e modo `Auto` Nintendo/Xbox. Persistido em `crystal_settings.ini` (`key_bind_0..15`, `pad_bind_0..15`). Validado in-game.
- [x] **Ciclo `v0.6.0` (commits `db62be6` .. `a45dddd`):**
  - **Presets de Mods QoL** (`Vanilla`, `QoL Light` com `Require Libra` + `Steal/Drop`, `Completionist`, `Reset Mods`) e **aba `Cheats` separada** (`Encounter Rate`, `Always Drop`, `Rare Drop Only`, `Always Steal`; removidos multiplicadores redundantes de EXP/Gil/AP e seus hooks/INI mortos).
  - **Overlays e Batalha:** linha `S:` tachada/esmaecida após roubar o inimigo; badges **`! MISSABLE`** em âmbar nas áreas perdíveis de FF II–VI (`runtime/src/missable_data.h`); **Painel Modder / Debug** (`AreaId`, `MapId`, IDs dos monstros, FPS/ms); **FPS pill** polido (limite `99 → 999`, topo direito) e **TURBO** centralizado no topo; **Turbo separado** para Mapa e Batalha (`2x / 3x / 4x`).
  - **FF V — `Learn Blue Magic on Any Job` + refresh *in live*** (`job_id = 19`, validado em batalha; `Passives`, `Stat Bonuses` e `Blue Magic` atualizam *in live* via `UserDataManager::get_OwnedCharacterList` + validação de `Il2CppClass*` em `Last.UI.MenuManager::Update`).
  - **LayeredFS & Launcher:** `mods_order.txt` com botões `Up`/`Down` e detecção automática de conflitos (`CONFLICT`); cards com `Playtime` automático (`meta.ini`), `Last played` e `Last backup`; botões secundários em 2ª linha sem corte; `Export Saves (.tar.gz)` e `Diagnostics` em `$CRYSTAL_DATA/exports/`; checagem assíncrona opcional de updates no GitHub (`CRYSTAL_NO_UPDATE_CHECK=1`); detecção de gamelib desatualizada via `libcrystal_game.so.meta` (ABI + hash de codegen); fix do **`Restart`** para reiniciar o jogo direto em vez de voltar ao Launcher.
  - **Vídeo & Input:** **Screenshot nativo (`F12` + `Screenshot Hotkey` configurável no controle)** limpo pós-shader em `$CRYSTAL_DATA/screenshots/<game_id>/` (com barreiras Vulkan corretas e suporte 8-bit/10-bit); sliders de **`Saturation` / `Contrast` / `Gamma`** + `Reset Color` no `postprocess.frag` (com **menu `F1` transparente** ao ajustar sliders de vídeo e FSR Sharpness); **`Button Prompt Style`** (`Auto` / `Nintendo` / `Xbox` / `PlayStation`).
  - **Estabilidade:** fallback de bins maiores + logging de marcos no `HLE_HEAP` (`hle_libc.c`). Smoke test headless: **6/6 PASS** (`FF1`–`FF6`).

## Comandos úteis
```bash
# Compilar host crystal_engine
cmake --build /games/crystal-recomp/crystal-recomp/build --target crystal_engine -j$(nproc)

# Smoke test headless nos 6 jogos
python3 /games/crystal-recomp/crystal-recomp/tools/smoke_test.py --duration 10

# Abrir launcher multi-jogo
cd /games/crystal-recomp/crystal-recomp && ./build/crystal_engine --launcher

# Rodar FF VI direto
cd /games/crystal-recomp/crystal-recomp && ./build/crystal_engine --game /games/crystal-recomp/games/ff6

# Rodar FF V direto
cd /games/crystal-recomp/crystal-recomp && CRYSTAL_GAME_LIB=/games/crystal-recomp/crystal-recomp/games/ff5/libcrystal_game.so ./build/crystal_engine --game /games/crystal-recomp/games/ff5
```
