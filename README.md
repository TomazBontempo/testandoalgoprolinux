# kio-rclonemount

Worker KIO (KDE Frameworks 6 / Qt 6) que expõe pontos de automount do
rclone como o protocolo virtual `rclonemount:/` no Dolphin. Os remotes
aparecem na visão **Rede** sem serem montados; cada um é montado pelo
systemd **somente quando você o abre**, e desmontado automaticamente
após ficar ocioso.

```text
Dolphin
   ↓
rclonemount:/MeuDrive        (URL virtual — respondida em memória)
   ↓
/mnt/cloud/MeuDrive          (caminho real — tocado só ao entrar)
   ↓
systemd .automount → .mount
   ↓
rclone mount
```

Ao longo deste guia, `MeuDrive` é um nome de exemplo — substitua pelo
nome de cada remote seu (ex.: `OneDrive`, `GoogleDrive`, `Dropbox`).

## Como funciona

O worker **não executa** `rclone mount`, `systemctl` nem `sudo`. Ele
apenas traduz endereços `rclonemount:/...` para os caminhos sob o
diretório de montagem — e escolhe *quando* tocar neles:

- **`stat()` do primeiro nível** (o que o Dolphin faz ao desenhar a
  Rede): respondido em memória — "é uma pasta, ícone `folder-remote`" —
  sem consultar o caminho real. Nenhum automount é acionado.
- **`listDir()` e leituras dentro de um remote** (quando você entra de
  fato): a URL é reescrita para o caminho real e encaminhada ao worker
  `file` via `KIO::ForwardingWorkerBase`. O primeiro acesso ao caminho
  é o que aciona a unidade `.automount` do systemd — somente a daquele
  remote.
- **`listDir()` da raiz** (`rclonemount:/`): listagem 100% sintética
  com um item por remote, sem tocar nenhum mount.

A tradução de caminhos é direta:

```text
rclonemount:/MeuDrive/Documentos → /mnt/cloud/MeuDrive/Documentos
```

**Sobre os nomes**: os nomes usados pelo worker são os dos **diretórios
de montagem** (subpastas de `MountRoot`), não necessariamente os nomes
internos cadastrados no `rclone config`. Exemplo:

```text
Remote no rclone:  onedrive-pessoal:
Ponto local:       /mnt/cloud/OneDrive
Remotes= no rc:    OneDrive
URL no Dolphin:    rclonemount:/OneDrive
```

## 1. Pré-requisito: montagem sob demanda com systemd

O plugin não monta nada — ele pressupõe que acessar
`/mnt/cloud/<Remote>` já monta o remote via systemd automount. Se você
ainda não tem isso, configure primeiro (uma vez por remote):

**a)** Tenha o remote configurado e funcionando no rclone:

```sh
rclone config          # criar/verificar o remote
rclone config file     # anotar o caminho do rclone.conf
rclone lsd MeuDrive:   # deve listar as pastas do topo do remote
```

Testar com `rclone lsd` antes de criar as units separa problemas de
autenticação do rclone de problemas no systemd/KIO.

**b)** Notas sobre FUSE, conforme a sua arquitetura:

- Se as units rodarem como **root** (units de sistema, como no exemplo
  abaixo) e quem acessa os arquivos for o seu usuário de desktop, a
  opção `allow_other` é necessária nas `Options` da unit — sem ela, só
  quem montou enxerga o filesystem.
- `user_allow_other` em `/etc/fuse.conf` só é exigido quando quem
  **monta** é um usuário não-root. Para units de sistema, normalmente
  não é preciso mexer nesse arquivo.
- O helper `mount.rclone` só é necessário se a unit usar `Type=rclone`
  (como no exemplo abaixo). Se não existir no seu sistema:

  ```sh
  sudo ln -s "$(which rclone)" /usr/sbin/mount.rclone
  ```

**c)** Crie o par de units. O nome dos arquivos deve espelhar o caminho
(`/mnt/cloud/MeuDrive` → `mnt-cloud-MeuDrive.*`); para caminhos com
espaços ou acentos, gere o nome correto com:

```sh
systemd-escape --path --suffix=mount /mnt/cloud/MeuDrive
systemd-escape --path --suffix=automount /mnt/cloud/MeuDrive
```

`/etc/systemd/system/mnt-cloud-MeuDrive.mount`:

```ini
[Unit]
Description=rclone mount de MeuDrive

[Mount]
What=MeuDrive:
Where=/mnt/cloud/MeuDrive
Type=rclone
Options=rw,_netdev,allow_other,args2env,vfs-cache-mode=writes,config=/CAMINHO/DO/rclone.conf,cache-dir=/var/cache/rclone
```

`/etc/systemd/system/mnt-cloud-MeuDrive.automount`:

```ini
[Unit]
Description=Automount de MeuDrive

[Automount]
Where=/mnt/cloud/MeuDrive
TimeoutIdleSec=300

[Install]
WantedBy=multi-user.target
```

**d)** Ative a `.automount` (não a `.mount` — quem monta é o gatilho):

```sh
sudo systemctl daemon-reload
sudo systemctl enable --now mnt-cloud-MeuDrive.automount

systemctl is-active mnt-cloud-MeuDrive.automount   # esperado: active
systemctl is-active mnt-cloud-MeuDrive.mount       # esperado: inactive
ls /mnt/cloud/MeuDrive                             # monta sob demanda e lista
```

> **Sobre o `TimeoutIdleSec`**: com `TimeoutIdleSec=300`, o systemd
> **tentará** desmontar o filesystem após cerca de cinco minutos sem
> acessos. A desmontagem real pode ocorrer depois disso, caso haja
> acessos residuais, arquivos abertos, diretórios em uso ou pela
> própria cadência das verificações de expiração. Em testes no Fedora,
> o desmonte ocorreu por volta de 8 minutos. Use ~15 minutos como
> critério prático para começar a investigar — não como garantia do
> systemd.

## 2. Compilação e instalação do plugin

Dependências no Fedora (em outras distros os nomes variam; o necessário
é CMake, extra-cmake-modules e os headers de desenvolvimento do Qt 6 e
do KF6 KIO/KConfig):

```sh
sudo dnf install git gcc-c++ cmake extra-cmake-modules \
    qt6-qtbase-devel kf6-kio-devel kf6-kconfig-devel
```

(`ninja-build` é opcional — acrescente `-G Ninja` ao configure se
preferir. Dependendo da versão do KF6, o configure pode pedir também
`kf6-ki18n-devel`, dependência do ecossistema KF6, não deste projeto.)

Descubra o diretório de plugins KIO do seu sistema — o plugin precisa
ficar junto dos workers oficiais:

```sh
find /usr -name 'file.so' -path '*kf6/kio*'
# Fedora/openSUSE: /usr/lib64/qt6/plugins/kf6/kio/
# Arch:            /usr/lib/qt6/plugins/kf6/kio/
# Debian/Ubuntu:   /usr/lib/x86_64-linux-gnu/qt6/plugins/kf6/kio/
```

Clone, compile e instale. O prefixo `/usr` faz o CMake do KDE calcular
o diretório de plugins da sua distribuição; com o padrão (`/usr/local`)
o plugin pode cair fora do caminho pesquisado pelo KDE:

```sh
git clone https://github.com/TomazBontempo/kio-rclonemount.git
cd kio-rclonemount
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
kbuildsycoca6 --noincremental   # atualiza o cache de protocolos do KDE
```

Confirme que `rclonemount.so` apareceu no diretório encontrado acima.

## 3. Configuração

Crie `~/.config/kio_rclonemountrc` listando **seus** remotes (os nomes
das subpastas de `MountRoot`):

```ini
[General]
MountRoot=/mnt/cloud
Remotes=MeuDrive,OutroDrive
DiagnosticMode=true
```

| Chave | Padrão | Descrição |
|---|---|---|
| `MountRoot` | `/mnt/cloud` | Raiz dos pontos de automount. |
| `Remotes` | *(vazio)* | Lista explícita de mountpoints. **Preenchida**: o worker usa a lista e os itens aparecem na Rede mesmo que a pasta ainda não exista. **Vazia**: o worker enumera os subdiretórios existentes de `MountRoot` (leitura do diretório-pai, que não aciona automounts) — nesse caso a pasta precisa existir. |
| `DiagnosticMode` | `true` | Fase de validação (abaixo). Mude para `false` para ativar. |

Comece **sempre** com `DiagnosticMode=true` numa instalação nova: nesse
modo o worker apenas registra as operações recebidas e **recusa
qualquer acesso ao disco** — nenhuma montagem é acionada. Para testes
rápidos, a variável de ambiente `KIO_RCLONEMOUNT_DIAGNOSTIC=1`/`=0`
sobrepõe a configuração.

## 4. Atalhos na visão Rede

Se você já tinha atalhos apontando diretamente para os caminhos reais,
eles continuarão montando tudo ao abrir a Rede. Faça backup e remova-os:

```sh
cp -a ~/.local/share/remoteview ~/.local/share/remoteview.before-kio 2>/dev/null

grep -Rni '^URL=file:///mnt/cloud' ~/.local/share/remoteview 2>/dev/null
# mova/apague os arquivos listados; o grep deve terminar sem resultados
```

Crie um atalho por remote — `~/.local/share/remoteview/MeuDrive.desktop`:

```ini
[Desktop Entry]
Icon=folder-remote
Name=MeuDrive
Type=Link
URL=rclonemount:/MeuDrive
```

(Há modelos prontos em `examples/remoteview/`.) Por fim, rode
`kbuildsycoca6 --noincremental` — não é estritamente exigido para os
atalhos, mas é inofensivo e evita estados desatualizados do cache.

Observação: entradas nativas que o KDE já mostra na Rede (ex.: um
"Google Drive" do `kio-gdrive`) são independentes destes atalhos —
mantenha-as ou oculte-as como preferir.

## 5. Validação (modo diagnóstico)

Com `DiagnosticMode=true`, todas as operações são registradas em
`~/.cache/kio_rclonemount/diagnostic.log` (e no journal do usuário,
categoria `kf.kio.workers.rclonemount`).

```sh
rm -f ~/.cache/kio_rclonemount/diagnostic.log
# Abra a Rede no Dolphin — SEM clicar nos atalhos
cat ~/.cache/kio_rclonemount/diagnostic.log
systemctl is-active mnt-cloud-MeuDrive.mount   # esperado: inactive
```

Repita o `rm -f` antes de cada rodada, para não misturar operações de
testes anteriores. Dá para validar também por terminal, sem o Dolphin:

```sh
kioclient ls 'rclonemount:/'          # lista os remotes, sem montar
kioclient ls 'rclonemount:/MeuDrive'  # em diagnóstico: só MODO-DIAGNOSTICO.txt
```

Interpretação:

- **Só linhas `stat` no log e mounts `inactive`** → perfeito. Siga
  para a ativação mantendo um atalho por remote.
- **Linhas `listDir` para um remote específico já ao abrir a Rede** →
  algum componente do Dolphin/KIO está listando os destinos
  antecipadamente. Use o modelo alternativo: remova os atalhos
  individuais e crie um único atalho com `URL=rclonemount:/` (modelo em
  `examples/remoteview/CloudDrives.desktop`). A listagem da raiz é
  sintética, então nada monta; só entrar em um remote específico monta.
- Se clicar num remote durante o diagnóstico, a pasta mostra apenas um
  marcador `MODO-DIAGNOSTICO.txt` e as demais operações são recusadas
  com mensagem explicativa — confirmação de que nada tocou o disco.

## 6. Ativação

Em `~/.config/kio_rclonemountrc`:

```ini
DiagnosticMode=false
```

Depois **feche todas as janelas do Dolphin e reabra**: a configuração é
lida quando o processo do worker inicia, e o KIO mantém workers em pool
por alguns minutos — um worker remanescente continuaria em modo
diagnóstico até ser reciclado. (Não é preciso rodar `kbuildsycoca6`
para mudança de configuração — só após instalar o plugin ou alterar
protocolos.)

## 7. Comportamento esperado

| Ação | Resultado |
|---|---|
| Abrir a Rede | Os atalhos aparecem e nenhum remote monta |
| Abrir um remote | Somente o remote acessado é montado (breve espera na primeira listagem) |
| Sair da pasta | O mount poderá ser desmontado após ficar realmente ocioso (ver nota do `TimeoutIdleSec` no passo 1) |
| Manter um arquivo aberto | O mount pode permanecer ativo — comportamento correto |
| Entrada extra na seção "Remote" da barra lateral | Pode aparecer enquanto o FUSE mount está ativo (observado no Fedora); é um indicador visual, não um problema |
| Fechar o Dolphin | Não é necessário para desmontar — nos testes o desmonte ocorreu com o Dolphin aberto em outra pasta |

No ambiente testado (Fedora KDE Plasma 6), previews de
imagens/vídeos/PDF e a abertura direta de arquivos funcionaram
normalmente: as operações são encaminhadas ao mount local e o worker
expõe o caminho real de cada arquivo (`UDS_LOCAL_PATH`). O
comportamento de aplicações externas pode variar conforme a integração
delas com URLs KIO.

## 8. Manutenção

- **Adicionar um remote**: repita o passo 1c–1d para o novo caminho,
  acrescente o nome em `Remotes=` e crie o `.desktop` correspondente.
- **Após atualização relevante do Qt/KDE Frameworks**: se o worker
  deixar de carregar ("protocolo desconhecido") ou apresentar
  incompatibilidade, recompile e reinstale (passo 2). Não é preciso
  recompilar preventivamente a cada atualização pequena.
- **Logs em produção**: as operações vão para o journal do usuário —

  ```sh
  journalctl --user -f | grep --line-buffered rclonemount
  ```

  O arquivo `~/.cache/kio_rclonemount/diagnostic.log` só é escrito em
  modo diagnóstico.

## 9. Desinstalação

Removê-lo não altera nem remove automaticamente as configurações do
rclone e do systemd. Há dois níveis:

### Remover apenas o KIO worker

```sh
# 1. Restaurar/remover os atalhos rclonemount:/
rm -f ~/.local/share/remoteview/*.desktop
cp -a ~/.local/share/remoteview.before-kio/. ~/.local/share/remoteview/ 2>/dev/null

# 2. Remover o plugin (diretório encontrado no passo 2)
sudo rm /usr/lib64/qt6/plugins/kf6/kio/rclonemount.so

# 3. Remover configuração e log
rm -f ~/.config/kio_rclonemountrc
rm -rf ~/.cache/kio_rclonemount

# 4. Atualizar o cache e reabrir o Dolphin
kbuildsycoca6 --noincremental
```

A montagem sob demanda continua funcionando por caminho
(`/mnt/cloud/...`) — só a camada visual do Dolphin é removida.

### Reverter também a montagem sob demanda

Somente se você quiser eliminar o passo 1 por completo:

```sh
sudo systemctl disable --now mnt-cloud-MeuDrive.automount
sudo systemctl stop mnt-cloud-MeuDrive.mount
sudo rm /etc/systemd/system/mnt-cloud-MeuDrive.{mount,automount}
sudo systemctl daemon-reload
```

Remova também o link `mount.rclone` (se criado só para isso) e
alterações em `/etc/fuse.conf` (se nenhum outro serviço as usar).
Os remotes do `rclone config` são independentes e só precisam ser
removidos se você quiser abandonar o rclone.

## 10. Solução de problemas

| Sintoma | Causa provável / ação |
|---|---|
| "Protocolo desconhecido: rclonemount" | Rode `kbuildsycoca6 --noincremental` e reabra o Dolphin; confirme o `.so` no diretório de plugins (`find /usr -name rclonemount.so`) |
| Abrir a Rede monta todos os remotes | Causa mais provável: atalho antigo remanescente — `grep -Rni '^URL=file:///mnt/cloud' ~/.local/share/remoteview` |
| Remote abre vazio com `MODO-DIAGNOSTICO.txt` | `DiagnosticMode` ainda é `true` — passo 6 |
| Remote não aparece na Rede | Nome ausente/errado em `Remotes=`; se `Remotes=` estiver **vazio**, a pasta precisa existir sob `MountRoot` (modo de descoberta automática) |
| Mount ocioso não solta após ~15 min | Descubra quem toca o caminho (gravando em arquivo — imprimir no terminal pode gerar acessos extras, e eventos sem caminho resolvido escapariam de um grep ao vivo): |

```sh
sudo fatrace -t -o /tmp/fatrace-cloud.log
# reproduza o cenário por 10–15 minutos, depois Ctrl+C e:
grep -F '/mnt/cloud' /tmp/fatrace-cloud.log

# referências presas (fd, cwd, mmap) enquanto montado:
sudo fuser -vm /mnt/cloud/MeuDrive
```

Em sistemas com Btrfs (Fedora), o `fatrace` pode emitir
`Failed to add watch for /` e `/home` ("Invalid cross-device link") —
são avisos sobre subvolumes, inofensivos: os demais filesystems,
incluindo o mount FUSE, continuam monitorados.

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
