.PHONY: all test test-headless clean
all:
	./build.sh
test: all
	python3 test.py
test-headless:
	./build.sh -DHEADLESS_ONLY=ON
	python3 test.py
clean:
	rm -f host_mq host_fifo host_sock client_mq client_fifo client_sock
