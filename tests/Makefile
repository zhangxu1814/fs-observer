CC = gcc
CFLAGS = -g -O2 -Wall -I../include -I../src
LDFLAGS = -lcmocka

# Test binaries
TESTS = test_histogram test_stream_output test_path_resolver test_html_report

# Source files under test
SRC_DIR = ../src

all: $(TESTS)

test_histogram: test_histogram.c $(SRC_DIR)/histogram.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_stream_output: test_stream_output.c $(SRC_DIR)/stream_output.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_path_resolver: test_path_resolver.c $(SRC_DIR)/path_resolver.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_html_report: test_html_report.c $(SRC_DIR)/html_report.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

check: $(TESTS)
	@for t in $(TESTS); do echo "=== $$t ===" && ./$$t || exit 1; done
	@echo "All unit tests passed."

clean:
	rm -f $(TESTS)
