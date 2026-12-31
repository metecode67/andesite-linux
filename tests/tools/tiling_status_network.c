/* Render the production swaybar block against a synthetic interface list. */
#define main status_main
#define getifaddrs fixture_getifaddrs
#define freeifaddrs fixture_freeifaddrs
#include "../../packages/desktop-tiling/src/status.c"
#undef main

static struct ifaddrs *fixture;
int fixture_getifaddrs(struct ifaddrs **head) { *head = fixture; return 0; }
void fixture_freeifaddrs(struct ifaddrs *head) { (void)head; }

int main(int argc, char **argv)
{
	struct ifaddrs rows[2] = {0};
	union { struct sockaddr_in v4; struct sockaddr_in6 v6; } ips[2] = {0};
	if (argc > 3)
		return 2;
	for (int n = 0; n < argc - 1; n++) {
		const char *p = argv[n + 1];
		rows[n].ifa_name = "test0";
		rows[n].ifa_flags = IFF_RUNNING;
		if (!strncmp(p, "down=", 5)) { rows[n].ifa_flags = 0; p += 5; }
		if (!strncmp(p, "lo=", 3)) { rows[n].ifa_flags |= IFF_LOOPBACK; p += 3; }
		if (inet_pton(AF_INET6, p, &ips[n].v6.sin6_addr) == 1) {
			ips[n].v6.sin6_family = AF_INET6;
			rows[n].ifa_addr = (struct sockaddr *)&ips[n].v6;
		} else if (inet_pton(AF_INET, p, &ips[n].v4.sin_addr) == 1) {
			ips[n].v4.sin_family = AF_INET;
			rows[n].ifa_addr = (struct sockaddr *)&ips[n].v4;
		} else {
			return 2;
		}
		if (n)
			rows[n - 1].ifa_next = &rows[n];
		else
			fixture = rows;
	}
	first = 1;
	network();
	return 0;
}
