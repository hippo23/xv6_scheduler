#include "kernel/types.h"
#include "user.h"

int main(void) {
  schedlog(999);

  sleep(180);

  for (int i = 0; i < 3; i++) {
    wait(0);
  }
  shutdown();

  exit(0);
}
