// Runs an Arduino-style program on Linux: setup() once, then loop() forever, with a short
// sleep so an idle loop does not spin a CPU core.
#include <Arduino.h>

#include <chrono>
#include <thread>

void setup();
void loop();

int main() {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  setup();
  for (;;) {
    loop();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}
