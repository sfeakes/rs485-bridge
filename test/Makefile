# Host-side tests (no ESP-IDF required)
host_test: host_test.c ../main/tracker.c ../main/bridge_core.c ../main/bridge_cfg.c ../main/logbuf.c
	$(CC) -std=c11 -Wall -Wextra -g -O1 -o $@ $^
clean:
	rm -f host_test
