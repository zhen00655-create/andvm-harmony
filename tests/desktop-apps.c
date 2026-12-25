// SPDX-License-Identifier: GPL-2.0-only
#include "apps.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
static void list(void) {
    for(int i=0;i<apps_count();i++){const struct desktop_app *a=apps_get(i);printf("%s\t%s\t%s\n",a->id,a->name,a->icon?a->icon:"");}
    puts("END");fflush(stdout);
}
int main(int argc,char **argv) {
    signal(SIGCHLD,SIG_IGN); // Match the long-running desktop process.
    apps_init();
    if(argc==3&&!strcmp(argv[1],"launch")) {
        GError *error=NULL;int ok=apps_launch(argv[2],&error);
        if(error){fprintf(stderr,"%s\n",error->message);g_error_free(error);}return ok?0:1;
    }
    list();
    if(argc==2&&!strcmp(argv[1],"watch"))for(int i=0;i<300;i++){usleep(50000);if(apps_poll())list();}
    return 0;
}
