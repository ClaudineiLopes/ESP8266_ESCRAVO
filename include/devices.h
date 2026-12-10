#pragma once

#include <Arduino.h>

struct SlaveOutput {
  uint8_t id;
  uint8_t gpio;
  bool pulse;
  uint32_t pulseMs;
};

// O ID corresponde ao campo "pino" do mestre; gpio identifica a saída física.
// O mapeamento cruzado compensa a ordem observada nas saídas do módulo.
constexpr SlaveOutput SLAVE_OUTPUTS[] = {
    {2, 4, true, 1000}, // saída 1 {2, 4, false, 0}
    {4, 2, true, 1000}, // saída 2 {4, 2, false, 0}
    //{5, 5, false, 0}, // saída 3 {5, 5, false, 0}
    
};
constexpr size_t SLAVE_OUTPUT_COUNT = sizeof(SLAVE_OUTPUTS) / sizeof(SLAVE_OUTPUTS[0]);


