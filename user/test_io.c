#include "kernel/types.h"
#include "user.h"

int main(void) {
  int sum = 0;
  for (int i = 0; i < 150; i++) {
    int pid = fork();
    if (pid == 0) {
      sleep(5);
      exit(0);
    } else {
      printf("adding %d to the parent\n", i);
      wait(&pid);
      sum += i;
    }
  }
  printf("The final sum is: %d\n", sum);
}
