all: central estafeta

central: central.c central.h
	gcc -pthread central.c -o central 

estafeta: estafeta.c central.h
	gcc -pthread estafeta.c -o estafeta

clean:
	rm -f central estafeta *.o 