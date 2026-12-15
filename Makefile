PROGRAMMES = peneau balance powermeteur melangeur

.PHONY: all $(PROGRAMMES) pi2

all: $(PROGRAMMES)

$(PROGRAMMES):
	$(MAKE) -C $@

pi2:
	+@bash compiler-pi2.sh
