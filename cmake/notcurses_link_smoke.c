// Link smoke test: proves that the notcurses core static library produced by
// cmake/Notcurses.vcxproj can be consumed with the same library directory and
// library name that TCMT.vcxproj uses.
#include <notcurses/notcurses.h>

int main(void){
  struct notcurses_options nopts = {0};
  struct notcurses* nc = notcurses_init(&nopts, stdout);
  if(nc == NULL){
    return 1;
  }
  notcurses_stop(nc);
  return 0;
}
