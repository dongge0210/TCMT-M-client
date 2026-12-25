// Link smoke test: proves that the notcurses core static library produced by
// cmake/Notcurses.vcxproj can be consumed with the same library directory and
// library name that TCMT.vcxproj uses.
//
// TCMT's TUI backend calls notcurses_core_init()/notcurses_stop() from the
// core library; notcurses_init() belongs to the media wrapper and is not part
// of notcurses-core.lib.
#include <notcurses/notcurses.h>

struct notcurses* notcurses_core_init(const notcurses_options* opts, FILE* outfp);

int main(void){
  notcurses_options nopts = {0};
  struct notcurses* nc = notcurses_core_init(&nopts, stdout);
  if(nc == NULL){
    return 1;
  }
  notcurses_stop(nc);
  return 0;
}
