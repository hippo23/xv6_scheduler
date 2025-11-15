#include "kernel/types.h"
#include "user/user.h"

int main() {
    volatile long long int dummy = 0;
    for (unsigned int j = 0; j < 10; j++) {
        sleep(20);
        printf("sleep %d done\n", j);
        for (unsigned int i = 0; i < 100000000; i++) {
            dummy += 1;
        }
    }

    printf("test_background has finished execution\n");
    exit(0);
}