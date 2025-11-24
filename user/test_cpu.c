#include "kernel/types.h"
#include "user/user.h"

int main() {
    schedlog(100000);
    for (int i = 0; i<6; i++) {
        if (fork() < 0) {
            printf("\nfork failed\n");
        }
    }
    volatile long long int dummy = 0;
    for (unsigned int i = 0; i < 100000000; i++) {
        for (unsigned int j = 0; j < 120; j++) {
            dummy += 1;
        }
    }
    printf("test_cpu has finished execution\n");
    exit(0);
}