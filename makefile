all: central

central: central.c central.h
	gcc -pthread central.c -o central 

clean:
	rm -f central *.o 