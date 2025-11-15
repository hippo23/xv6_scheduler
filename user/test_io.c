#include "kernel/types.h"
#include "user/user.h"

int seconds = 20;

int main() {
    int x = 0;
    for (int i = 0; i < 100; i++){
        x++;
    }
    sleep(seconds * 5);
    for (int i = 0; i < 100; i++){
        x++;
    }
    sleep(seconds * 5);
    printf("test_cpu has finished execution\n");
    exit(0);
}