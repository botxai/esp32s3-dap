.PHONY: setup build sync clean

setup:
	./scripts/bootstrap.sh

build:
	./scripts/build.sh

sync:
	./scripts/apply-overlay.sh

clean:
	rm -rf .deps
