/* btctl-client: send one command line to btd's control socket and print the reply.
 * usage: btctl-client [-s socket] cmd args...   (exit 0 if last line starts with "ok") */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char **argv){
    const char *sock = getenv("BTD_SOCK") ? getenv("BTD_SOCK") : "/root/bt/btd.sock";
    int i = 1;
    if (argc > 2 && !strcmp(argv[1], "-s")){ sock = argv[2]; i = 3; }
    if (i >= argc){ fprintf(stderr, "usage: %s [-s sock] command [args]\n", argv[0]); return 2; }
    char cmd[512] = "";
    for (; i < argc; i++){ strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 2); if (i < argc - 1) strcat(cmd, " "); }
    strcat(cmd, "\n");
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    strncpy(sa.sun_path, sock, sizeof sa.sun_path - 1);
    if (connect(s, (struct sockaddr*)&sa, sizeof sa) < 0){ fprintf(stderr, "error btd not running (%s)\n", sock); return 3; }
    if (write(s, cmd, strlen(cmd)) < 0) return 3;
    char buf[1024], cur[256], last[256] = ""; int n, cl = 0;
    while ((n = read(s, buf, sizeof buf)) > 0){
        fwrite(buf, 1, n, stdout); fflush(stdout);
        for (int k = 0; k < n; k++){
            if (buf[k] == '\n'){ cur[cl] = 0; strcpy(last, cur); cl = 0; }
            else if (cl < (int)sizeof cur - 1) cur[cl++] = buf[k];
        }
    }
    close(s);
    return strncmp(last, "ok", 2) == 0 ? 0 : 1;
}
