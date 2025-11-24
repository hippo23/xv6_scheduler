#include "kernel/types.h"
#include "user/user.h"

int main()
{
    schedlog(15);
    for (int i = 0; i < 5; i++){
        volatile long long int dummy = 0;
        int c_pid = fork();
        if (c_pid == 0){
            for (unsigned int i = 0; i < 1000000; i++){
                dummy += 1;
            }
            exit(0);
        } else {}
    }

    for (int i = 0; i < 5; i++){
        wait(0);
    }
    printf("test_fork has finished execution\n");
    exit(0);
}