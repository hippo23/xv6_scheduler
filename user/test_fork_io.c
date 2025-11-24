#include "kernel/types.h"
#include "user/user.h"

int seconds = 20;
int N_PROC = 6;

int main() {
    schedlog(999);

    for (int i = 0; i < N_PROC; i++){
        int pid = fork();
        if (pid < 0){
            //printf("fork failed\n");
            exit(1);
        } else if (pid == 0){
            sleep(180);
            //printf("child %d has finished execution\n", i);
            exit(0);
        }
    }

    for (int i = 0; i < N_PROC; i++){
        wait(0);
    }
    //printf("test_fork_io has finished execution\n");

    for (int i = 0; i < 3; i++) {
        wait(0);
    }
    shutdown();

    exit(0);
}