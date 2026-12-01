#define _GNU_SOURCE
#include <signal.h>
#include <unistd.h>
#include <stdio.h>
static void h(int s, siginfo_t *si, void *c) {
  (void)c;
  char b[128]; int n=snprintf(b,sizeof b,"SIG %d addr=%p\n",s,si->si_addr);
  write(2,b,n); _exit(99);
}
int main(void){
  struct sigaction sa; sa.sa_sigaction=h; sigemptyset(&sa.sa_mask); sa.sa_flags=SA_SIGINFO;
  sigaction(SIGSEGV,&sa,0); sigaction(SIGBUS,&sa,0);
  return 0;
}
