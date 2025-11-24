#include "kernel/types.h"
#include "user/user.h"

int main() {
    schedlog(999);

    volatile long long int dummy = 0;
    for (unsigned int j = 0; j < 10; j++) {
        sleep(18);
        //printf("sleep %d done\n", j);
        for (unsigned int i = 0; i < 40000000; i++) {
            dummy += 1;
        }
    }

    //printf("test_background has finished execution\n");

    for (int i = 0; i < 3; i++) {
        wait(0);
    }
    shutdown();

    exit(0);
}