#ifndef NODE_CONFIG_H
#define NODE_CONFIG_H

/* Domyslna konfiguracja instancji CPU node (nadpisywana przez scripts/build_all.sh) */
#ifndef CPU_UDP_PORT
#define CPU_UDP_PORT 6000
#endif

#ifndef INE_IP_A
#define INE_IP_A 127
#endif
#ifndef INE_IP_B
#define INE_IP_B 0
#endif
#ifndef INE_IP_C
#define INE_IP_C 0
#endif
#ifndef INE_IP_D
#define INE_IP_D 1
#endif

#ifndef INE_UDP_PORT
#define INE_UDP_PORT 5000
#endif

#endif /* NODE_CONFIG_H */
