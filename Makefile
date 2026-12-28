.PHONY: check build

check:
	blood test
	blood check
	blood lint
	$(MAKE) build
	test "$$(build/bloodyd | build/bloody)" = Bloody

build:
	mkdir -p build
	blood build daemon.main -o build/bloodyd
	blood build desktop.main -o build/bloody
