# Project: TFTP_Client
PROJECT_NAME = TFTP_Client

SHELL := /bin/sh
SOURCES = main.c $(wildcard sources/*.c)
HEADERS = $(wildcard includes/*.h)
INCLUDES = -I./includes
OBJECTS := $(addprefix make-build/objects/,$(notdir $(SOURCES:%.c=%.o)))
COMPILER = gcc
FLAGS = -Wall -Wextra -g -std=c11 -D_POSIX_C_SOURCE=200809L $(INCLUDES)

.PHONY: all files-discovered create-directory clean

all: files-discovered create-directory $(PROJECT_NAME)

$(PROJECT_NAME): $(OBJECTS)
	$(COMPILER) $(OBJECTS) -o make-build/$(PROJECT_NAME)

make-build/objects/%.o: sources/%.c
	@mkdir -p make-build/objects
	$(COMPILER) $(FLAGS) -c $< -o $@

make-build/objects/%.o: %.c
	@mkdir -p make-build/objects
	$(COMPILER) $(FLAGS) -c $< -o $@

files-discovered:
	@echo "Headers used:"
	@for file in $(HEADERS); do echo "    $$file"; done
	@echo "Sources compiled:"
	@for file in $(SOURCES); do echo "    $$file"; done
	@echo "Objects generated:"
	@for file in $(OBJECTS); do echo "    $$file"; done

create-directory:
	@echo "Creating output folders in $(CURDIR)"
	@mkdir -p make-build/objects

clean:
	rm -rf make-build
