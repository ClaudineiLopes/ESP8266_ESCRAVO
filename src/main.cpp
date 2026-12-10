#include <Arduino.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <limits.h>
#include <string.h>
#include "config.h"
#include "devices.h"

// Valida se o endereço IP do escravo está dentro do intervalo permitido (1 a 254).
static_assert(SLAVE_IP > 0 && SLAVE_IP < 255, "SLAVE_IP deve estar entre 1 e 254.");

// O namespace anônimo é usado para encapsular variáveis e funções que não precisam ser acessadas fora deste arquivo.
namespace {

  // Cria uma instância do servidor web na porta 80.
  ESP8266WebServer server(80);

  // Define os endereços IP do escravo, mestre, gateway e máscara de sub-rede usando os valores definidos em config.h.
  const IPAddress slaveIp(192, 168, 1, SLAVE_IP);
  const IPAddress masterIp(MASTER_IP);
  const IPAddress gateway(WIFI_GATEWAY);
  const IPAddress subnet(WIFI_SUBNET);

  // Envia um relatório de status a cada 2 segundos.
  const unsigned long reportIntervalMs = 2000UL;

  // Aguarda 3 segundos entre tentativas de reconexão.
  const unsigned long reconnectIntervalMs = 3000UL;
  const unsigned long pulseCooldownMs = 500UL;
  const uint32_t maxPulseDurationMs = 10000UL;
  constexpr uint8_t outputOnLevel = HIGH;
  constexpr uint8_t outputOffLevel = LOW;

  unsigned long lastReport = 0;
  unsigned long lastWifiAttempt = 0;
  bool pulseActive[SLAVE_OUTPUT_COUNT] = {};
  uint32_t pulseDeadline[SLAVE_OUTPUT_COUNT] = {};
  unsigned long lastPulseCompleted[SLAVE_OUTPUT_COUNT] = {};
  bool pulseHasCompleted[SLAVE_OUTPUT_COUNT] = {};
  bool stateReportPending = false;

  int findOutputIndex(int id) {
    for (size_t i = 0; i < SLAVE_OUTPUT_COUNT; ++i) {
      if (SLAVE_OUTPUTS[i].id == id) {
        return static_cast<int>(i);
      }
    }
    return -1;
  }

  bool requireAuthentication() {
    if (strlen(WEB_AUTH_USERNAME) == 0 || strlen(WEB_AUTH_PASSWORD) == 0) {
      server.send(503, "text/plain; charset=utf-8",
                  "Configure WEB_AUTH_USERNAME e WEB_AUTH_PASSWORD em config.h.");
      return false;
    }
    if (!server.authenticate(WEB_AUTH_USERNAME, WEB_AUTH_PASSWORD)) {
      server.requestAuthentication(BASIC_AUTH, "ESP8266 Escravo");
      return false;
    }
    return true;
  }

  void reportPinState(const SlaveOutput &output) {
    if (WiFi.status() != WL_CONNECTED) {
      return;
    }

    String url;
    url.reserve(80);
    url += F("http://");
    url += masterIp.toString();
    url += F("/updateSlaveStatus");

    String payload;
    payload.reserve(40);
    payload += F("esp=");
    payload += SLAVE_IP;
    payload += F("&pino=");
    payload += output.id;
    payload += F("&status=");
    payload += digitalRead(output.gpio) == outputOnLevel ? '1' : '0';

    WiFiClient client;
    HTTPClient request;
    if (!request.begin(client, url)) {
      Serial.printf("Não foi possível iniciar HTTP para a saída ID %u.\n",
                    static_cast<unsigned int>(output.id));
      return;
    }
    request.setTimeout(1500);
    request.setAuthorization(WEB_AUTH_USERNAME, WEB_AUTH_PASSWORD);
    request.addHeader("Content-Type", "application/x-www-form-urlencoded");
    const int responseCode = request.POST(payload);
    request.end();
    if (responseCode < 200 || responseCode >= 300) {
      Serial.printf("Falha ao reportar saída ID %u ao mestre: HTTP %d.\n",
                    static_cast<unsigned int>(output.id), responseCode);
    }
  }

  void reportAllStates() {
    if (WiFi.status() != WL_CONNECTED) {
      return;
    }

    for (size_t i = 0; i < SLAVE_OUTPUT_COUNT; ++i) {
      reportPinState(SLAVE_OUTPUTS[i]);
    }
  }

  bool resolveRequestedOutput(int &outputIndex) {
    if (!server.hasArg("pino")) {
      server.send(400, "text/plain; charset=utf-8", "Parâmetro pino obrigatório.");
      return false;
    }
    const String rawPin = server.arg("pino");
    char *end = nullptr;
    const long parsedPin = strtol(rawPin.c_str(), &end, 10);
    if (rawPin.length() == 0 || end == rawPin.c_str() || *end != '\0' ||
        parsedPin < 0 || parsedPin > UINT8_MAX) {
      server.send(400, "text/plain; charset=utf-8", "Parâmetro pino inválido.");
      return false;
    }
    outputIndex = findOutputIndex(static_cast<int>(parsedPin));
    if (outputIndex < 0) {
      server.send(400, "text/plain; charset=utf-8", "Pino não configurado.");
      return false;
    }
    return true;
  }

  void handleToggle() {
    if (!requireAuthentication()) {
      return;
    }
    int outputIndex = -1;
    if (!resolveRequestedOutput(outputIndex)) {
      return;
    }
    const SlaveOutput &output = SLAVE_OUTPUTS[outputIndex];
    if (output.pulse) {
      server.send(409, "text/plain; charset=utf-8",
                  "Saída configurada para comando de pulso.");
      return;
    }
    digitalWrite(output.gpio, digitalRead(output.gpio) == outputOnLevel
                                  ? outputOffLevel
                                  : outputOnLevel);
    stateReportPending = true;
    server.send(200, "text/plain; charset=utf-8", "OK");
  }

  void handlePulse() {
    if (!requireAuthentication()) {
      return;
    }
    int outputIndex = -1;
    if (!resolveRequestedOutput(outputIndex)) {
      return;
    }
    const SlaveOutput &output = SLAVE_OUTPUTS[outputIndex];
    if (!output.pulse) {
      server.send(409, "text/plain; charset=utf-8",
                  "Saída não está configurada para pulso.");
      return;
    }
    if (output.pulseMs == 0 || output.pulseMs > maxPulseDurationMs) {
      server.send(503, "text/plain; charset=utf-8",
                  "Configure uma duração de pulso entre 1 e 10000 ms.");
      return;
    }
    if (!server.hasArg("duracao")) {
      server.send(400, "text/plain; charset=utf-8",
                  "Duração do pulso obrigatória.");
      return;
    }
    const String rawDuration = server.arg("duracao");
    uint32_t requestedDuration = 0;
    bool validDuration = rawDuration.length() > 0 && rawDuration.length() <= 10;
    for (size_t i = 0; validDuration && i < rawDuration.length(); ++i) {
      const char digit = rawDuration[i];
      if (digit < '0' || digit > '9') {
        validDuration = false;
        break;
      }
      const uint32_t value = static_cast<uint32_t>(digit - '0');
      if (requestedDuration > (UINT32_MAX - value) / 10U) {
        validDuration = false;
        break;
      }
      requestedDuration = requestedDuration * 10U + value;
    }
    if (!validDuration) {
      server.send(400, "text/plain; charset=utf-8",
                  "Duração do pulso inválida.");
      return;
    }
    if (requestedDuration != output.pulseMs) {
      server.send(409, "text/plain; charset=utf-8",
                  "Duração diverge da configuração do escravo.");
      return;
    }
    if (pulseActive[outputIndex]) {
      server.send(409, "text/plain; charset=utf-8",
                  "Pulso já ativo; comando repetido ignorado.");
      return;
    }
    if (pulseHasCompleted[outputIndex] &&
        millis() - lastPulseCompleted[outputIndex] < pulseCooldownMs) {
      server.send(429, "text/plain; charset=utf-8",
                  "Aguarde antes de acionar outro pulso.");
      return;
    }

    digitalWrite(output.gpio, outputOnLevel);
    pulseActive[outputIndex] = true;
    pulseDeadline[outputIndex] = millis() + output.pulseMs;
    stateReportPending = true;
    server.send(200, "text/plain; charset=utf-8", "OK");
  }

  bool anyPulseActive() {
    for (size_t i = 0; i < SLAVE_OUTPUT_COUNT; ++i) {
      if (pulseActive[i]) {
        return true;
      }
    }
    return false;
  }

  void processPulseTimers() {
    const uint32_t now = millis();
    for (size_t i = 0; i < SLAVE_OUTPUT_COUNT; ++i) {
      if (pulseActive[i] &&
          static_cast<int32_t>(now - pulseDeadline[i]) >= 0) {
        digitalWrite(SLAVE_OUTPUTS[i].gpio, outputOffLevel);
        pulseActive[i] = false;
        lastPulseCompleted[i] = millis();
        pulseHasCompleted[i] = true;
        stateReportPending = true;
      }
    }
  }

  void maintainWiFi() {
    const unsigned long now = millis();
    if (WiFi.status() == WL_CONNECTED ||
        now - lastWifiAttempt < reconnectIntervalMs) {
      return;
    }
    lastWifiAttempt = now;
    Serial.println(F("Tentando conectar/reconectar ao Wi-Fi..."));
    WiFi.reconnect();
  }

}  // namespace

void setup() {
  Serial.begin(115200);
  
  for (size_t i = 0; i < SLAVE_OUTPUT_COUNT; ++i) {
    digitalWrite(SLAVE_OUTPUTS[i].gpio, outputOffLevel);
    pinMode(SLAVE_OUTPUTS[i].gpio, OUTPUT);
    digitalWrite(SLAVE_OUTPUTS[i].gpio, outputOffLevel);
  }

  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);

  if (!WiFi.config(slaveIp, gateway, subnet)) {
    Serial.println(F("Erro ao configurar o IP fixo do escravo."));
  }

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lastWifiAttempt = millis();

  server.on("/toggle", HTTP_POST, handleToggle);
  server.on("/pulse", HTTP_POST, handlePulse);
  
  server.onNotFound([]() {
    if (!requireAuthentication()) {
      return;
    }
    server.send(404, "text/plain; charset=utf-8", "Rota não encontrada.");
  });
  server.begin();

  Serial.print(F("Servidor do escravo iniciado em "));
  Serial.println(slaveIp.toString());
}

void loop() {
  
  server.handleClient();
  maintainWiFi();
  processPulseTimers();

  if (WiFi.status() == WL_CONNECTED && !anyPulseActive() &&
      (stateReportPending || millis() - lastReport >= reportIntervalMs)) {
    lastReport = millis();
    reportAllStates();
    stateReportPending = false;
  }
}
