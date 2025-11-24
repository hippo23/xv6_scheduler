
#include "kernel/types.h"
#include "user/user.h"

int main()
{
  schedlog(999);

  volatile long long int dummy = 0;
  for (unsigned int i = 0; i < 60000000; i++)
  {
    for (unsigned int j = 0; j < 120; j++)
    {
      dummy += 1;
    }
  }
  //printf("test_cpu has finished execution\n");

  for (int i = 0; i < 3; i++) {
    wait(0);
  }
  shutdown();

  exit(0);
}
