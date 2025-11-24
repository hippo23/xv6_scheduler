#include "kernel/types.h"
#include "user/user.h"

int main()
{
    schedlog(1000);
    for (int i = 0; i < 5; i++){
        volatile long long int dummy = 0;
        int c_pid = fork();
        if (c_pid == 0){
            for (unsigned int i = 0; i < 10000000; i++){
                for (unsigned int j = 0; j < 160; j++){
                    dummy += i % 100;
                }
            }
            exit(0);
        } else {}
    }

    for (int i = 0; i < 5; i++){
        wait(0);
    }
    exit(0);
}