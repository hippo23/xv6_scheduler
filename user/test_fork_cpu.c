#include "kernel/types.h"
#include "user/user.h"

int N_PROC = 6;

int f(){
  volatile long long int dummy = 0;
  for (unsigned int i = 0; i < 20000000; i++)
  {
    for (unsigned int j = 0; j < 58; j++)
    {
      dummy += 1;
    }
  }
return dummy;
}

int main() {
    schedlog(999);

    for (int i = 0; i < N_PROC; i++){
        int pid = fork();
        if (pid < 0){
            //printf("fork failed\n");
            exit(1);
        } else if (pid == 0){
            f();
            //printf("child %d has finished execution\n", i);
            exit(0);
        }
    }
    for (int i = 0; i < N_PROC; i++){
        wait(0);
    }
    //printf("test_fork_cpu has finished execution\n");

    for (int i = 0; i < 3; i++) {
        wait(0);
    }
    shutdown();    

    exit(0);
}