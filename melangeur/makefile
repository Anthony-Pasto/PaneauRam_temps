CXX = g++
CXXFLAGS = -std=c++11 -pthread -MMD -MP
LDLIBS = -lmosquitto

SOURCES := main.cpp Recettes.cpp Keyboard.cpp Mqtt.cpp Mutex.cpp SerialPort.cpp
OBJETS := $(SOURCES:.cpp=.o)

melangeur: $(OBJETS)
	$(CXX) -pthread -o $@ $^ $(LDLIBS)

-include $(OBJETS:.o=.d)

.PHONY: clean
clean:
	rm -f melangeur $(OBJETS) $(OBJETS:.o=.d)
