/* gentoopad-panel sys|net|pwr -- the system panels, one program
 * (docs/panels.md): each is its own window, with its own app_id
 * (gentoopad-sys, -net, -pwr), so the frame tells them apart. */
#include <stdio.h>
#include <string.h>

int pwr_main(int argc, char **argv);
int sys_main(int argc, char **argv);
int net_main(int argc, char **argv);

int main(int argc, char **argv)
{
	static const struct { const char *name; int (*run)(int, char **); } P[] = {
		{ "pwr", pwr_main }, { "sys", sys_main }, { "net", net_main },
	};
	for (unsigned i = 0; argc > 1 && i < sizeof P / sizeof P[0]; i++)
		if (!strcmp(argv[1], P[i].name)) {
			argv[1] = argv[0];	/* the program's path: its data lies beside it */
			return P[i].run(argc - 1, argv + 1) ? 1 : 0;
		}
	fprintf(stderr, "usage: gentoopad-panel sys|net|pwr\n");
	return 2;
}
