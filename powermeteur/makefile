CXX = g++
CXXFLAGS = -std=c++11 -pthread -MMD -MP
LDLIBS = -lmosquitto

SOURCES := main.cpp PowerMeter.cpp Elkor.cpp Keyboard.cpp Mqtt.cpp Mutex.cpp SerialPort.cpp
OBJETS := $(SOURCES:.cpp=.o)

powermeteur: $(OBJETS)
	$(CXX) -pthread -o $@ $^ $(LDLIBS)

-include $(OBJETS:.o=.d)

.PHONY: clean
clean:
	rm -f powermeteur $(OBJETS) $(OBJETS:.o=.d)
