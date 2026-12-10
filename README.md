# Firmware do ESP8266 escravo

Este projeto PlatformIO compila para o módulo ESP8266 ESP-12F. O ESP8266 atua
como servidor HTTP e troca estados/comandos com o firmware mestre ESP32.

## Rede e autenticação

Configure `include/config.h` com os dados da rede Wi-Fi e credenciais HTTP Basic
idênticas às do mestre. O IP do escravo é `192.168.1.101` (`SLAVE_IP=101`) e o
IP do mestre é `192.168.1.100` (`MASTER_IP`). O gateway e a máscara atuais são
`192.168.1.1` e `255.255.255.0`; ajuste-os se a rede usar outros valores.

O IP fixo do escravo precisa estar reservado para este módulo no roteador e não
pode ser usado por outro dispositivo.

## GPIOs e IDs

Os números enviados pelo mestre são IDs lógicos. `include/devices.h` relaciona
cada ID à saída física do ESP8266:

| Dispositivo no painel | ID lógico | GPIO físico ESP8266 |
|---|---:|---:|
| Quarto, Iluminação | 2 | GPIO4 |
| Sala, Televisão | 4 | GPIO2 |

O mapeamento cruzado corresponde à ordem observada nas saídas deste módulo.
No estado atual, ambas as saídas usam `Toggle` e são inicializadas em LOW.
GPIO6–GPIO11 estão ligados à flash e não devem ser usados como I/O.

GPIO2 é pino de boot do ESP8266 e precisa estar em nível alto durante a
inicialização. Como a saída está configurada como ativa em HIGH, não ligue um
relé ou carga diretamente a esse pino: use um driver com isolamento/polaridade
que mantenha a carga desligada durante o boot, ou mova a saída para um GPIO
mais apropriado. O firmware coloca as saídas em LOW assim que inicia, mas não
consegue controlar o nível do pino antes disso.

### Configurar uma saída como pulso

Para habilitar um pulso de 2 segundos, configure o mesmo ID nos dois projetos.
Por exemplo, para o ID `2`, altere a entrada correspondente em
`ESP32_MESTRE/include/devices.h` para `DeviceMode::Pulse, 2000` e, neste arquivo,
configure a entrada `{2, 4, true, 2000}` em `SLAVE_OUTPUTS`. Deixe as demais
saídas com `Toggle` no mestre e `false, 0` no escravo. O painel exibirá um botão
**Acionar pulso** para essa saída.

O escravo não aceita toggle em saída configurada como pulso, nem pulso em saída
configurada como toggle. Requisições repetidas durante o pulso são rejeitadas;
após o término há um intervalo mínimo de 500 ms antes de permitir outro pulso.
O temporizador usa `millis()` e não bloqueia o servidor. Os relatórios de estado
são adiados durante o pulso para que uma requisição HTTP de status não atrase o
desligamento; o mestre registra a confirmação do acionamento e recebe o estado
desligado após o término.

## Protocolo HTTP

- O mestre alterna uma saída configurada como `Toggle` usando `POST /toggle`
  com HTTP Basic Auth,
  `Content-Type: application/x-www-form-urlencoded` e `pino=<id>` no corpo.
  IDs aceitos: `2` e `4`.
- Para saídas configuradas como `Pulse`, o mestre usa `POST /pulse` com o mesmo
  formato; a duração é definida no firmware do escravo.
- A cada 2 segundos, o escravo reporta cada saída ao mestre com
  `POST /updateSlaveStatus`, enviando `esp=101&pino=<id>&status=<0|1>` no corpo,
  também autenticado.
- O mestre deve reconhecer o escravo de ID `101` e os IDs lógicos de saída `2`
  e `4`. O contrato de rotas e os valores de autenticação precisam coincidir
  com os configurados no firmware mestre.
- O servidor escuta na porta HTTP padrão `80`. O firmware tenta reconectar ao
  Wi-Fi sem bloquear o tratamento do servidor em um loop de conexão infinito.

## Build e gravação

Abra esta pasta no VS Code/PlatformIO e execute **Build** e **Upload** para o
ambiente `esp12e` (perfil PlatformIO compatível com o ESP-12F).
Módulos ESP-12F sem placa USB precisam de alimentação regulada de 3,3 V e do
circuito de boot/gravação apropriado.
