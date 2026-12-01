#include <stdio.h>
#include <sys/auxv.h>
int main(void){
 printf("PHDR=%lx PHENT=%lx PHNUM=%lx BASE=%lx ENTRY=%lx EXECFN=%lx PLATFORM=%s\n",
  getauxval(AT_PHDR), getauxval(AT_PHENT), getauxval(AT_PHNUM), getauxval(AT_BASE),
  getauxval(AT_ENTRY), getauxval(AT_EXECFN), (char*)getauxval(AT_PLATFORM));
 return 0;
}
