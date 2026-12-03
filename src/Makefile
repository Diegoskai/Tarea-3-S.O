CXX      = g++
CXXFLAGS = -Wall -Wextra -std=c++17
LDLIBS   = -lpthread
TARGET   = simulador

all: $(TARGET)

$(TARGET): src/main.cpp
	$(CXX) $(CXXFLAGS) -o $(TARGET) src/main.cpp $(LDLIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
