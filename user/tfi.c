#include "kernel/types.h"
#include "user/user.h"

int main() {
  for (int i = 0; i < 5; i++) {
    if (fork() == 0) {
      char *argv[] = {"test_io", 0};
      exec("test_io", argv);
    }
  }

  for (int i = 0; i < 5; i++) {
    wait(0);
  }
}
