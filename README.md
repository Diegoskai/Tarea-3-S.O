# Tarea 3 – Sistemas Operativos: Simulador de asignación de archivos

Simulador en C++17 de los tres métodos de asignación de almacenamiento secundario:
**contigua**, **enlazada** e **indexada**. El disco se divide lógicamente en bloques. Cada 2 s se
crean archivos de tamaño aleatorio. Desde los 30 s, cada 5 s se elimina un archivo al azar y se
simula un acceso a una posición lógica de un archivo al azar. La simulación termina cuando un
archivo nuevo no cabe (por falta de espacio o, en contigua, por fragmentación externa) y al final
se muestran estadísticas.

## Integrantes
- Diego Peñailillo – diego.penailillo@mail.udp.cl
- Martin Estay – martin.estay@mail.udp.cl

## Video de demostración
https://drive.google.com/file/d/1Is6Snwaa5yoJOWoH-Bf40tFWtbvRSdz3/view?usp=sharing

## Compilación

Requiere un ambiente UNIX (Linux/macOS) con `g++` y `make`.

```bash
make
# equivalente a:
g++ -Wall -Wextra -std=c++17 -o simulador src/main.cpp -lpthread
```

Compila sin warnings con los flags exigidos.

## Ejecución

**Modo interactivo** (pide cada parámetro y lo valida):

```bash
./simulador
```

**Modo por argumentos:**

```bash
./simulador <discoMB> <bloqueKB> <metodo> <minKB> <maxKB> [escala]
```

| Parámetro  | Descripción                                                        |
|------------|--------------------------------------------------------------------|
| `discoMB`  | Tamaño del disco en MB (entero > 0)                                |
| `bloqueKB` | Tamaño de bloque en KB (entero > 0, menor o igual que el disco)    |
| `metodo`   | `contigua` / `enlazada` / `indexada` (también `c`/`e`/`i` o `1`/`2`/`3`) |
| `minKB`    | Tamaño mínimo de los archivos generados (KB)                       |
| `maxKB`    | Tamaño máximo de los archivos generados (KB), `>= minKB` y `<=` disco |
| `escala`   | *(Opcional)* Acelera el reloj de la simulación. Por defecto `1` = tiempo real. Ej.: `10` hace que los "2 s" duren 0,2 s reales. Solo sirve para hacer pruebas rápidas. |

Ejemplos:

```bash
./simulador 1 4 contigua 8 64      # disco pequeño: se dibuja el mapa de bloques
./simulador 1 4 enlazada 8 64
./simulador 1 4 indexada 8 64
./simulador 16 1 indexada 200 900  # archivos que necesitan varios bloques índice
```

Si el disco tiene 256 bloques o menos, después de cada evento se dibuja el **mapa del disco**:
`.` = libre, letra = bloques de un archivo, `#` = bloque índice.

### Validaciones
- Todos los valores deben ser enteros positivos. En modo interactivo se vuelve a preguntar si un valor no es válido; en modo por argumentos el programa muestra un error y el uso correcto.
- El bloque no puede ser más grande que el disco y el disco debe tener al menos 2 bloques.
- `minKB <= maxKB <= tamaño del disco`.
- El método debe ser uno de los tres válidos.

## Funcionamiento

### Representación del disco (`class Disco`)
- `dueno[b]`: id del archivo dueño del bloque `b`, o `-1` si está libre (mapa de bloques libres/ocupados).
- `siguiente[b]`: puntero guardado en el bloque `b` (lo usan las cadenas de la asignación enlazada y de los índices enlazados).
- `esIndice[b]`: indica si el bloque es un bloque índice.
- `libres`: contador de bloques libres.

Cada archivo se guarda en un **directorio** (`map<int, Archivo>`) con su tamaño y la lista ordenada
de sus bloques de datos (y de índice). Así siempre se sabe qué bloques usa cada archivo y en qué parte del disco están.

### Métodos de asignación
Se usa un puntero de **4 bytes**.

| Método    | Bloques necesarios | Búsqueda de bloques | Localizar posición lógica `p` | Accesos |
|-----------|--------------------|---------------------|-------------------------------|---------|
| Contigua  | `⌈tam / B⌉` | *First-fit*: primer hueco con suficientes bloques consecutivos | `inicio + p / B` | 1 |
| Enlazada  | `⌈tam / (B − 4)⌉`, porque cada bloque guarda un puntero al siguiente | Cualquier bloque libre (elegido al azar, así quedan dispersos) | Recorrer la cadena desde el primer bloque, siguiendo los punteros `siguiente[]` | `k + 1` (k = bloque lógico) |
| Indexada  | `⌈tam / B⌉` de datos + bloques índice | Cualquier bloque libre | Leer el/los índice(s) y luego el bloque de datos | `j + 2` (j = n.º de índice donde está la entrada) |

**Indexada con varios índices:** un bloque índice tiene `P = B / 4` punteros. Si el archivo
necesita más de `P` bloques de datos, se usa el **esquema enlazado de índices**: cada bloque índice guarda
`P − 1` punteros a datos y 1 puntero al siguiente índice. Por ejemplo, con bloques de 1 KB
(P = 256), el bloque lógico 347 está en el 2º índice, entrada 92, así que cuesta 3 accesos (índice 1, índice 2 y el bloque de datos).

### Hilos y eventos periódicos
Se usan 3 hilos (`std::thread`) que comparten el estado del disco, protegido con un `mutex`:
1. **Creador**: crea un archivo en t = 0, 2, 4, … s.
2. **Eliminador**: en t = 30, 35, 40, … s elimina un archivo al azar y libera sus bloques (también los bloques índice).
3. **Accesos**: en t = 30, 35, 40, … s elige un archivo y una posición lógica (en bytes) al azar. Muestra el bloque lógico, el offset, el bloque físico, el recorrido hecho y la cantidad de accesos.

Los hilos esperan con `condition_variable::wait_for`. Así, cuando la simulación termina, se despiertan de inmediato y el programa no se queda colgado esperando.

### Fragmentación externa
Después de cada creación y eliminación se calcula:

```
fragmentación externa = 1 − (hueco libre más grande / total de bloques libres)
```

junto con la cantidad de huecos. Con esos valores se guarda la evolución (promedio y máximo).
En **contigua** la fragmentación externa puede impedir crear un archivo aunque haya bloques
libres suficientes. En ese caso la simulación termina con el motivo `FRAGMENTACION EXTERNA`. En
**enlazada** e **indexada** también se mide, pero no impide asignar, porque cualquier bloque libre sirve.

### Término y estadísticas
La simulación termina cuando no se puede crear un archivo. Se informa:
- Motivo del término y tamaño del archivo que no se pudo crear.
- Mapa final del disco (si tiene 1024 bloques o menos).
- Bloques ocupados/libres, % de uso, datos útiles, espacio usado por punteros, bloques índice y fragmentación interna.
- Archivos creados, eliminados y que quedaron en disco.
- Fragmentación externa final, promedio y máxima.
- Cantidad de accesos simulados y **promedio de accesos** para localizar un bloque.

## Decisiones de diseño
- **C++17 + pthreads** (`std::thread`, `std::mutex`, `std::condition_variable`), compilado con `-lpthread`.
- **Un solo mutex** para todo el estado: las operaciones son cortas y así se evitan condiciones de carrera entre crear, eliminar y acceder.
- **First-fit** en contigua, por ser simple y mostrar bien cómo se va formando la fragmentación externa.
- **Bloques aleatorios** en enlazada/indexada, para que se vea que los bloques de un archivo no tienen por qué estar juntos.
- Los archivos no se crean físicamente. Solo se simulan sus bloques.
- Si al momento de eliminar o acceder no hay archivos, el evento se informa y se omite.
