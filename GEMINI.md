# Regras do Workspace (xCloud-PS5)

## PS4: Sem console físico — SOMENTE `shadPS4`
- **Rafael NÃO possui um PS4 físico.**
- **NUNCA** peça, sugira ou liste como pendência "testar em hardware real de PS4" ou "testar em um PS4 físico".
- Todos os testes, benchmarks, depurações e validações de builds de PS4 (`build-ps4`, `eboot.bin`, `.pkg`) devem ser realizados **exclusivamente no emulador `shadPS4`**.

## Arquitetura compartilhada e controle de release
- Sempre reutilize telas, assets e fluxos compartilhados (`src/ui/`, `src/input/`, `src/app/`) em novos ports — nunca recrie telas (ex.: Login/Onboarding) do zero por plataforma.
- Nunca altere ou pule o número de versão combinado da release nem execute `git commit`, `git push` ou publique release sem pedido explícito e validação manual nos alvos definidos.

## Invariantes técnicos por plataforma
- **webOS SDL2/Wayland (`src/input/kbm_webos.cpp`)**: nunca habilite `SDL_SetRelativeMouseMode(SDL_TRUE)` (dispara `relative_mode_warp` quebrado no Wayland da LG, causando teleporte/tremida). Mantenha captura raw em 3 níveis: `evdev` → `hidraw` → `absolute-delta`.
- **webOS NDL v2 (`src/media/hw_decoder_webos.cpp`)**: timestamps (`pts`) devem ser em **milissegundos** (não microssegundos), `info.audio.pcm.layout = nullptr`, e envie um frame silencioso inicial estéreo S16LE (`pts = 0`) logo após `NDL_DirectMediaLoad` (evita tela preta/sem som no webOS 23+).
- **GFN / ABYA fila (`src/gfn/gfn_session.cpp`)**: sempre acompanhe atualizações de `sessionControlInfo.ip` em `controlBase_` (nunca bloqueie migração de host por salto na posição da fila) e filtre snapshots de réplicas divergentes via `requestStatus.serverId` (evita `HTTP 503 SESSION_REQUEST_IN_QUEUE_ABANDONED` e oscilações de posição).
