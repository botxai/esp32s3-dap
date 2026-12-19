.PHONY: setup build clean

setup:
	./scripts/bootstrap.sh

build:
	./scripts/build.sh

clean:
	rm -rf .deps
