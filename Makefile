PROGRAMMES = peneau balance powermeteur melangeur

.PHONY: all $(PROGRAMMES)

all: $(PROGRAMMES)

$(PROGRAMMES):
	$(MAKE) -C $@
