# Copyright (c) 2026 Jokubas M.
# SPDX-License-Identifier: Apache-2.0

# every board under boards/, by its directory name
BOARDS := $(notdir $(patsubst %/,%,$(dir $(wildcard $(CURDIR)/boards/*/*/board.yml))))
# the workspace's virtualenv when there is one, else west from PATH
WEST ?= $(firstword $(wildcard $(CURDIR)/../.venv/bin/west $(CURDIR)/../../.venv/bin/west) west)

all: $(BOARDS)

$(BOARDS):
	$(WEST) build -b $@ -d $(CURDIR)/build/$@ $(CURDIR)

boards:
	@echo $(BOARDS)

test:
	$(MAKE) -C $(CURDIR)/tests/host

clean:
	rm -rf $(CURDIR)/build

.PHONY: all $(BOARDS) boards test clean
