/* ClipVault: a clipboard vault for Windows, drawn with CUI.
 *
 *   ClipVault.exe             your own vault, in %LOCALAPPDATA%\ClipVault
 *   ClipVault.exe --demo      a second vault with sample clips, kept apart
 *   ClipVault.exe --settings  open straight on the settings dialog
 *
 * Ctrl K opens the command palette; Enter copies the selected clip back.
 */
#include "clipvault.h"

#include <stdbool.h>
#include <string.h>

int main(int argc, char **argv) {
    clipvault_options opts;
    memset(&opts, 0, sizeof opts);
    opts.lang = -1;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--demo") == 0) {
            opts.demo = true;
            opts.seed = true;
        }
        if (strcmp(argv[i], "--settings") == 0) opts.settings = true;
        if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "zh") == 0 || strcmp(v, "1") == 0) opts.lang = 1;
            else if (strcmp(v, "en") == 0 || strcmp(v, "0") == 0) opts.lang = 0;
        }
    }
    return clipvault_run(&opts);
}
