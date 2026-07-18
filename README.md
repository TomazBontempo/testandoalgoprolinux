# kio-rclonemount

Worker KIO (KDE Frameworks 6 / Qt 6) que expõe os pontos de automount do
rclone como o protocolo virtual `rclonemount:/`, para que **abrir a visão
Network do Dolphin não dispare os automounts do systemd**. Somente entrar
de fato em um remote aciona o mount daquele remote — e apenas dele.

Nada muda na configuração existente: o `rclone`, as units do `systemd`, os
pontos em `/mnt/cloud` e o timeout de cinco minutos continuam exatamente
como estão. O worker roda como o seu usuário e não executa `sudo` nem
`systemctl`: o simples acesso ao caminho `/mnt/cloud/<remote>/...` já
aciona o automount configurado.

## Como funciona

Os atalhos da Network deixam de apontar para `file:///mnt/cloud/...` e
passam a apontar para URLs virtuais:

```ini
URL=rclonemount:/OneDrive
URL=rclonemount:/GoogleDrive
```

- **`stat(rclonemount:/OneDrive)`** (o que o Dolphin faz ao montar a tela
  da Network): respondido **em memória** — "é uma pasta, ícone
  `folder-remote`" — sem consultar `/mnt/cloud/OneDrive`. Os rclones
  permanecem inativos.
- **`listDir(rclonemount:/OneDrive)`** (duplo clique no atalho): a URL é
  reescrita para `file:///mnt/cloud/OneDrive` e encaminhada ao worker
  `file` via `KIO::ForwardingWorkerBase`. O acesso ao caminho real dispara
  `mnt-cloud-OneDrive.automount → mnt-cloud-OneDrive.mount → rclone mount`.
  Somente o OneDrive é montado.
- **`listDir(rclonemount:/)`** (raiz do protocolo): listagem 100%
  sintética com um item por remote — base do atalho alternativo
  "Cloud Drives" (ver abaixo).

A tradução de caminhos é direta:

```text
rclonemount:/OneDrive/Documentos   → /mnt/cloud/OneDrive/Documentos
rclonemount:/GoogleDrive/Projetos  → /mnt/cloud/GoogleDrive/Projetos
```

O protocolo é registrado no KDE pelo `rclonemount.json` embutido no
plugin, o mesmo mecanismo usado pelo `kio-gdrive`.

## Compilação e instalação

Dependências: CMake ≥ 3.16, extra-cmake-modules, Qt 6 (Core) e
KDE Frameworks 6 (KIO e KConfig, pacotes de desenvolvimento).

No Fedora KDE Plasma:

```sh
sudo dnf install cmake gcc-c++ extra-cmake-modules \
    qt6-qtbase-devel kf6-kio-devel kf6-kconfig-devel
```

Antes de compilar, confirme onde ficam os plugins KIO no seu sistema —
o `.so` precisa cair no mesmo diretório dos workers oficiais:

```sh
ls /usr/lib64/qt6/plugins/kf6/kio/    # deve listar file.so, sftp.so etc.
```

Compilação (o prefixo `/usr` garante a instalação nesse diretório; o
padrão do CMake, `/usr/local`, ficaria fora do caminho de plugins do KDE):

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
kbuildsycoca6   # atualiza o cache de protocolos do KDE
```

Verifique o resultado:

```sh
ls /usr/lib64/qt6/plugins/kf6/kio/rclonemount.so
```

## Fase 1 — diagnóstico (padrão)

Há um detalhe crítico a verificar por protótipo: **quais operações o
Dolphin chama ao montar a tela da Network** (`stat()` apenas, ou também
`listDir()` antecipado). Por isso o worker inicia, por padrão, em **modo
de diagnóstico**: registra todas as operações recebidas e **nunca** toca
`/mnt/cloud` — nada é montado. Todas as operações encaminháveis do
`ForwardingWorkerBase` (`get`, `put`, `mkdir`, `rename`, `copy`, `del`,
`symlink`, `chmod`, `setModificationTime`) são sobrescritas e recusadas
enquanto o diagnóstico estiver ativo; `stat`/`listDir`/`mimetype` são
respondidas apenas com dados sintéticos.

1. Copie a configuração de exemplo e ajuste os remotes:

   ```sh
   cp examples/kio_rclonemountrc ~/.config/kio_rclonemountrc
   ```

2. **Substitua** os atalhos antigos da visão Network. Os atalhos atuais
   (`onedrive-rclone.desktop`, `googledrive-rclone.desktop`) apontam
   diretamente para `file:///mnt/cloud/...` — se permanecerem, haverá
   entradas duplicadas e eles continuarão montando os dois drives. Faça
   backup, remova-os e só então instale os novos:

   ```sh
   mkdir -p ~/remoteview-backup
   mv ~/.local/share/remoteview/onedrive-rclone.desktop \
      ~/.local/share/remoteview/googledrive-rclone.desktop \
      ~/remoteview-backup/ 2>/dev/null

   # confira se não sobrou nenhum atalho apontando para /mnt/cloud
   grep -l 'file:///mnt/cloud' ~/.local/share/remoteview/*.desktop 2>/dev/null

   mkdir -p ~/.local/share/remoteview
   cp examples/remoteview/OneDrive.desktop examples/remoteview/GoogleDrive.desktop ~/.local/share/remoteview/
   ```

3. Limpe o log de execuções anteriores, abra **Network** no Dolphin
   (sem clicar nos atalhos) e consulte o log:

   ```sh
   rm -f ~/.cache/kio_rclonemount/diagnostic.log
   # ... abrir Network no Dolphin ...
   cat ~/.cache/kio_rclonemount/diagnostic.log
   ```

   Repita o `rm -f` antes de cada rodada de teste, para que operações de
   rodadas anteriores não se misturem às atuais.

   (As mesmas linhas vão para o journal, categoria de log
   `kf.kio.workers.rclonemount`.)

4. Interprete o resultado:

   - **Só aparece `stat`** para `rclonemount:/OneDrive` e
     `rclonemount:/GoogleDrive` → a solução com os dois ícones exatamente
     como estão é viável. Siga para a Fase 2 mantendo os dois atalhos.
   - **Aparece `listDir` para ambos** já ao abrir a Network → use a
     alternativa completamente segura: remova os dois atalhos e instale
     apenas `examples/remoteview/CloudDrives.desktop`, que aponta para
     `rclonemount:/`. Abrir "Cloud Drives" lista os remotes de forma
     sintética (não monta nada); somente entrar em OneDrive ou GoogleDrive
     aciona o respectivo mount. Custa um clique adicional, mas elimina
     qualquer ambiguidade.

5. Se clicar em um remote durante o diagnóstico, a pasta mostra apenas um
   marcador `MODO-DIAGNOSTICO.txt` e qualquer outra operação é recusada
   com uma mensagem explicativa — confirmação visual de que nada foi
   encaminhado ao disco.

## Fase 2 — versão definitiva

Após validar o log, edite `~/.config/kio_rclonemountrc`:

```ini
DiagnosticMode=false
```

Depois **feche completamente e reabra o Dolphin**: a configuração é lida
quando o processo do worker inicia, e o KIO mantém workers vivos em um
pool por alguns minutos — um worker remanescente continuaria em modo
diagnóstico até ser reciclado.

Nenhuma recompilação é necessária. A partir daí:

```text
Abrir Network        → stat()    → não monta
Abrir OneDrive       → listDir() → monta somente OneDrive
Abrir GoogleDrive    → listDir() → monta somente GoogleDrive
```

Para testes rápidos, a variável de ambiente `KIO_RCLONEMOUNT_DIAGNOSTIC=1`
(ou `=0`) sobrepõe a configuração.

## Configuração (`~/.config/kio_rclonemountrc`)

| Chave | Padrão | Descrição |
|---|---|---|
| `MountRoot` | `/mnt/cloud` | Raiz dos pontos de automount. |
| `Remotes` | *(vazio)* | Lista explícita (ex.: `OneDrive,GoogleDrive`). Se vazia, o worker enumera os subdiretórios de `MountRoot` — leitura do diretório-pai, que não atravessa os mountpoints e não aciona automounts. |
| `DiagnosticMode` | `true` | Fase 1. Mude para `false` na Fase 2. |

## Desinstalação e rollback

Para voltar exatamente ao estado anterior (nada além disto foi alterado —
as units do systemd e a configuração do rclone nunca são tocadas):

```sh
# 1. Remover o plugin
sudo rm /usr/lib64/qt6/plugins/kf6/kio/rclonemount.so
kbuildsycoca6

# 2. Remover a configuração e o log de diagnóstico
rm -f ~/.config/kio_rclonemountrc
rm -rf ~/.cache/kio_rclonemount

# 3. Restaurar os atalhos originais
rm -f ~/.local/share/remoteview/OneDrive.desktop \
      ~/.local/share/remoteview/GoogleDrive.desktop \
      ~/.local/share/remoteview/CloudDrives.desktop
mv ~/remoteview-backup/*.desktop ~/.local/share/remoteview/ 2>/dev/null
```

Reinicie o Dolphin em seguida. Se preferir apenas desativar temporariamente
o worker sem desinstalar, basta restaurar os atalhos antigos: sem URLs
`rclonemount:/` em uso, o worker nunca é iniciado.

## Estrutura do projeto

```text
.
├── CMakeLists.txt
├── rclonemount.json          # registro do protocolo (embutido no plugin)
├── examples/                 # config e atalhos .desktop de exemplo
└── src/
    ├── CMakeLists.txt
    ├── main.cpp              # kdemain + metadados do plugin
    ├── rclonemountworker.h
    └── rclonemountworker.cpp # stat/listDir sintéticos + ForwardingWorkerBase
```

Licença: GPL-2.0-or-later.
