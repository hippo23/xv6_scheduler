#include "kernel/types.h"
#include "user/user.h"

int main() {
  if (fork() == 0){
    char *argv[] = {"test_fork_cpu", 0};
    exec("test_fork_cpu", argv);
  }

  if (fork() == 0){
    char *argv[] = {"test_fork_cpu", 0};
    exec("test_fork_io", argv);
  }

  for (int i = 0; i < 2; i++){
    wait(0);
  }
}
