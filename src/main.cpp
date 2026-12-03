#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace std;
using Reloj = chrono::steady_clock;

constexpr int TAM_PUNTERO = 4;        
constexpr double PERIODO_CREACION = 2;  
constexpr double INICIO_EVENTOS = 30;   
constexpr double PERIODO_ELIMINAR = 5;  
constexpr double PERIODO_ACCESO = 5;     
constexpr int LIBRE = -1;               
constexpr int FIN_CADENA = -1;          

enum class Metodo { CONTIGUA, ENLAZADA, INDEXADA };

string nombreMetodo(Metodo m) 
{
    switch (m) 
    {
        case Metodo::CONTIGUA: return "contigua";
        case Metodo::ENLAZADA: return "enlazada";
        case Metodo::INDEXADA: return "indexada";
    }
    return "?";
}

struct Parametros {
    long long discoMB = 0;     
    long long bloqueKB = 0;    
    Metodo metodo = Metodo::CONTIGUA;
    long long minKB = 0;       
    long long maxKB = 0;       
    double escala = 1.0;       
};

struct Archivo 
{
    int id = 0;
    long long tamBytes = 0;
    vector<int> bloquesDatos;           
    vector<int> bloquesIndice;          
    vector<vector<int>> contenidoIndice;
    int inicio = -1;                    
    int primero = -1;                   
    long long bytesPunteros = 0;        
    int totalBloques() const { return (int)(bloquesDatos.size() + bloquesIndice.size()); }
};


struct ResultadoAcceso
{
    int bloqueLogico = 0;   
    int bloqueFisico = 0;   
    long long offset = 0;   
    int accesos = 0;        
    string detalle;         
};


struct Fragmentacion
{
    int bloquesLibres = 0;
    int huecos = 0;          
    int huecoMayor = 0;      
    double porcentaje = 0;   
};


class Disco
{
public:
    Disco(long long bytesDisco, int bytesBloque)
        : tamBloque(bytesBloque),
          nBloques((int)(bytesDisco / bytesBloque)),
          dueno(nBloques, LIBRE),
          siguiente(nBloques, FIN_CADENA),
          esIndice(nBloques, false),
          libres(nBloques) {}

    const int tamBloque;      
    const int nBloques;       
    vector<int> dueno;        
    vector<int> siguiente;    
    vector<bool> esIndice;    
    int libres;               

    void ocupar(int b, int idArchivo, bool indice = false)
{
        dueno[b] = idArchivo;
        esIndice[b] = indice;
        --libres;
    }
    void liberar(int b) 
{
        dueno[b] = LIBRE;
        siguiente[b] = FIN_CADENA;
        esIndice[b] = false;
        ++libres;
    }

    int buscarHuecoContiguo(int n) const 
{
        int largo = 0;
        for (int b = 0; b < nBloques; ++b)
          {
            if (dueno[b] == LIBRE) 
            {
                if (++largo == n) return b - n + 1;
            } else 
            {
                largo = 0;
            }
        }
        return -1;
    }

    
    
    vector<int> tomarBloquesLibres(int n, mt19937 &rng) const 
{
        vector<int> candidatos;
        candidatos.reserve(libres);
        for (int b = 0; b < nBloques; ++b)
            if (dueno[b] == LIBRE) candidatos.push_back(b);
        
        for (int i = 0; i < n; ++i) 
        {
            uniform_int_distribution<int> d(i, (int)candidatos.size() - 1);
            swap(candidatos[i], candidatos[d(rng)]);
        }
        candidatos.resize(n);
        return candidatos;
    }

    Fragmentacion calcularFragmentacion() const 
{
        Fragmentacion f;
        int largo = 0;
        for (int b = 0; b <= nBloques; ++b) 
        {
            if (b < nBloques && dueno[b] == LIBRE)
            {
                ++largo;
            } else if (largo > 0)
            {
                f.huecos++;
                f.bloquesLibres += largo;
                f.huecoMayor = max(f.huecoMayor, largo);
                largo = 0;
            }
        }
        if (f.bloquesLibres > 0)
            f.porcentaje = 100.0 * (1.0 - (double)f.huecoMayor / f.bloquesLibres);
        return f;
    }

    
    string mapa() const
{
        static const string simbolos =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        ostringstream os;
        for (int b = 0; b < nBloques; ++b)
          {
            if (b % 64 == 0) os << "    " << setw(6) << b << " | ";
            if (dueno[b] == LIBRE) os << '.';
            else if (esIndice[b]) os << '#';
            else os << simbolos[dueno[b] % simbolos.size()];
            if (b % 64 == 63 || b == nBloques - 1) os << '\n';
        }
        return os.str();
    }
};

class Simulador
{
public:
    explicit Simulador(const Parametros &p)
        : par(p),
          disco(p.discoMB * 1024 * 1024, (int)(p.bloqueKB * 1024)),
          rng(random_device{}()) {}

    void ejecutar();

private:
    Parametros par;
    Disco disco;
    mt19937 rng;
    map<int, Archivo> archivos;     
    mutex mtx;                      
    condition_variable cv;          
    atomic<bool> corriendo{true};
    Reloj::time_point t0;


    int siguienteId = 1;
    int creados = 0, eliminados = 0, accesosRealizados = 0;
    long long accesosTotales = 0;
    double sumaFrag = 0;            
    int muestrasFrag = 0;
    double fragMaxima = 0;
    string motivoTermino;
    long long tamFallido = 0;

  
    double tiempo() const 
{
        return chrono::duration<double>(Reloj::now() - t0).count() * par.escala;
    }
    string marca() const {
        ostringstream os;
        os << "[t=" << fixed << setprecision(1) << setw(6) << tiempo() << "s] ";
        return os.str();
    }
    
    bool dormir(double seg)
{
        unique_lock<mutex> lk(mtx);
        auto dur = chrono::duration<double>(seg / par.escala);
        return !cv.wait_for(lk, dur, [this] { return !corriendo.load(); });
    }
    bool dormirHasta(double tSim)
{
        double resta = tSim - tiempo();
        return resta <= 0 ? corriendo.load() : dormir(resta);
    }
    void registrarFragmentacion()
{
        Fragmentacion f = disco.calcularFragmentacion();
        sumaFrag += f.porcentaje;
        muestrasFrag++;
        fragMaxima = max(fragMaxima, f.porcentaje);
    }
    string textoFrag() const
{
        Fragmentacion f = disco.calcularFragmentacion();
        ostringstream os;
        os << "frag. externa=" << fixed << setprecision(2) << f.porcentaje << "% ("
           << f.huecos << " huecos, mayor=" << f.huecoMayor << " bloques, libres="
           << f.bloquesLibres << "/" << disco.nBloques << ")";
        return os.str();
    }
    void terminar(const string &motivo)
{
        motivoTermino = motivo;
        corriendo = false;
        cv.notify_all();
    }

    
    bool crearArchivo();
    void eliminarArchivo();
    void accederArchivo();
    ResultadoAcceso localizar(const Archivo &a, long long pos) const;
    void imprimirMapaSiPequeno();
    void imprimirEstadisticas();

    // --- hilos ---
    void hiloCreador();
    void hiloEliminador();
    void hiloAccesos();
};

bool Simulador::crearArchivo() 
{
    uniform_int_distribution<long long> dTam(par.minKB * 1024, par.maxKB * 1024);
    long long tam = dTam(rng);
    const int B = disco.tamBloque;

    Archivo a;
    a.id = siguienteId;
    a.tamBytes = tam;

    if (par.metodo == Metodo::CONTIGUA) 
    {
        int n = (int)((tam + B - 1) / B);
        int ini = disco.buscarHuecoContiguo(n);
        if (ini < 0) {
            tamFallido = tam;
            if (disco.libres >= n)
                terminar("FRAGMENTACION EXTERNA: hay " + to_string(disco.libres) +
                         " bloques libres pero ningun hueco contiguo de " + to_string(n) +
                         " bloques");
            else
                terminar("ESPACIO INSUFICIENTE: se necesitan " + to_string(n) +
                         " bloques y solo quedan " + to_string(disco.libres));
            return false;
        }
        a.inicio = ini;
        for (int b = ini; b < ini + n; ++b)
          {
            disco.ocupar(b, a.id);
            a.bloquesDatos.push_back(b);
        }
    } else if (par.metodo == Metodo::ENLAZADA) 
    {
        int util = B - TAM_PUNTERO;
        int n = (int)((tam + util - 1) / util);
        if (disco.libres < n) 
        {
            tamFallido = tam;
            terminar("ESPACIO INSUFICIENTE: se necesitan " + to_string(n) +
                     " bloques y solo quedan " + to_string(disco.libres));
            return false;
        }
        a.bloquesDatos = disco.tomarBloquesLibres(n, rng);
        for (int i = 0; i < n; ++i) {
            int b = a.bloquesDatos[i];
            disco.ocupar(b, a.id);
            disco.siguiente[b] = (i + 1 < n) ? a.bloquesDatos[i + 1] : FIN_CADENA;
        }
        a.primero = a.bloquesDatos[0];
        a.bytesPunteros = (long long)n * TAM_PUNTERO;
    } 
    else 
    {
        int n = (int)((tam + B - 1) / B);
        int P = B / TAM_PUNTERO;                 
        int porIndice = (n <= P) ? P : P - 1;    
        int ni = (n + porIndice - 1) / porIndice;
        if (disco.libres < n + ni)
        {
            tamFallido = tam;
            terminar("ESPACIO INSUFICIENTE: se necesitan " + to_string(n + ni) +
                     " bloques (" + to_string(n) + " datos + " + to_string(ni) +
                     " indice) y solo quedan " + to_string(disco.libres));
            return false;
        }
        vector<int> bl = disco.tomarBloquesLibres(n + ni, rng);
        a.bloquesIndice.assign(bl.begin(), bl.begin() + ni);
        a.bloquesDatos.assign(bl.begin() + ni, bl.end());
        a.contenidoIndice.resize(ni);
        for (int j = 0; j < ni; ++j) 
        {
            disco.ocupar(a.bloquesIndice[j], a.id, true);
            disco.siguiente[a.bloquesIndice[j]] = (j + 1 < ni) ? a.bloquesIndice[j + 1] : FIN_CADENA;
        }
        for (int i = 0; i < n; ++i) 
        {
            disco.ocupar(a.bloquesDatos[i], a.id);
            a.contenidoIndice[i / porIndice].push_back(a.bloquesDatos[i]);
        }
        a.bytesPunteros = (long long)n * TAM_PUNTERO + (long long)(ni - 1) * TAM_PUNTERO;
    }

    siguienteId++;
    creados++;
    archivos[a.id] = a;
    registrarFragmentacion();

    
    ostringstream os;
    os << marca() << "CREAR    archivo_" << a.id << " (" << fixed << setprecision(1)
       << tam / 1024.0 << " KB) -> " << a.bloquesDatos.size() << " bloques de datos";
    if (!a.bloquesIndice.empty()) os << " + " << a.bloquesIndice.size() << " indice";
    os << " | ";
    if (par.metodo == Metodo::CONTIGUA)
    {
        os << "bloques [" << a.inicio << ".." << a.inicio + (int)a.bloquesDatos.size() - 1 << "]";
    } 
    else
    {
        if (!a.bloquesIndice.empty())
        {
            os << "indice{";
            for (size_t j = 0; j < a.bloquesIndice.size(); ++j)
                os << (j ? "," : "") << a.bloquesIndice[j];
            os << "} ";
        }
        os << (par.metodo == Metodo::ENLAZADA ? "cadena: " : "datos: ");
        size_t lim = min<size_t>(a.bloquesDatos.size(), 8);
        for (size_t i = 0; i < lim; ++i)
            os << (i ? (par.metodo == Metodo::ENLAZADA ? "->" : ",") : "") << a.bloquesDatos[i];
        if (a.bloquesDatos.size() > lim) os << " ...(+" << a.bloquesDatos.size() - lim << ")";
        if (par.metodo == Metodo::ENLAZADA) os << "->NULL";
    }
    os << "\n" << string(11, ' ') << textoFrag() << "\n";
    cout << os.str();
    imprimirMapaSiPequeno();
    return true;
}

void Simulador::eliminarArchivo() 
{
    if (archivos.empty()) {
        cout << marca() << "ELIMINAR (no hay archivos que eliminar)\n";
        return;
    }
    uniform_int_distribution<int> d(0, (int)archivos.size() - 1);
    auto it = next(archivos.begin(), d(rng));
    Archivo &a = it->second;
    for (int b : a.bloquesDatos) disco.liberar(b);
    for (int b : a.bloquesIndice) disco.liberar(b);
    int liberados = a.totalBloques();
    int id = a.id;
    archivos.erase(it);
    eliminados++;
    registrarFragmentacion();

    cout << marca() << "ELIMINAR archivo_" << id << " -> " << liberados
         << " bloques liberados\n" << string(11, ' ') << textoFrag() << "\n";
    imprimirMapaSiPequeno();
}

ResultadoAcceso Simulador::localizar(const Archivo &a, long long pos) const
{
    ResultadoAcceso r;
    const int B = disco.tamBloque;
    ostringstream det;

    if (par.metodo == Metodo::CONTIGUA) 
    {
        r.bloqueLogico = (int)(pos / B);
        r.offset = pos % B;
        r.bloqueFisico = a.inicio + r.bloqueLogico;
        r.accesos = 1;
        det << "inicio(" << a.inicio << ") + " << r.bloqueLogico << " = " << r.bloqueFisico;
    }
    else if (par.metodo == Metodo::ENLAZADA) 
    {
        int util = B - TAM_PUNTERO;
        r.bloqueLogico = (int)(pos / util);
        r.offset = pos % util;
        int b = a.primero;
        r.accesos = 1;                       
        det << b;
        for (int i = 0; i < r.bloqueLogico; ++i) 
        {
            b = disco.siguiente[b];          
            r.accesos++;
            if (i < 6) det << "->" << b;
            else if (i == 6) det << "->...";
        }
        if (r.bloqueLogico > 6) det << "->" << b;
        r.bloqueFisico = b;
    } 
    else 
    {
        r.bloqueLogico = (int)(pos / B);
        r.offset = pos % B;
        int P = B / TAM_PUNTERO;
        int porIndice = (a.bloquesDatos.size() <= (size_t)P) ? P : P - 1;
        int j = r.bloqueLogico / porIndice;  
        det << "indice ";
        for (int k = 0; k <= j; ++k) det << (k ? "->" : "") << a.bloquesIndice[k];
        r.bloqueFisico = a.contenidoIndice[j][r.bloqueLogico % porIndice];
        r.accesos = (j + 1) + 1;             
        det << " [entrada " << r.bloqueLogico % porIndice << "] -> " << r.bloqueFisico;
    }
    r.detalle = det.str();
    return r;
}

void Simulador::accederArchivo()
{
    if (archivos.empty()) 
    {
        cout << marca() << "ACCESO   (no hay archivos a los que acceder)\n";
        return;
    }
    uniform_int_distribution<int> d(0, (int)archivos.size() - 1);
    const Archivo &a = next(archivos.begin(), d(rng))->second;
    uniform_int_distribution<long long> dPos(0, a.tamBytes - 1);
    long long pos = dPos(rng);
    ResultadoAcceso r = localizar(a, pos);
    accesosRealizados++;
    accesosTotales += r.accesos;

    cout << marca() << "ACCESO   archivo_" << a.id << " posicion logica " << pos
         << " B -> bloque logico " << r.bloqueLogico << ", offset " << r.offset
         << " | bloque fisico " << r.bloqueFisico << " | accesos: " << r.accesos << "\n"
         << string(11, ' ') << "recorrido: " << r.detalle << "\n";
}

void Simulador::imprimirMapaSiPequeno() 
{
    if (disco.nBloques <= 256) cout << disco.mapa();
}
void Simulador::hiloCreador() 
{
    for (int k = 0; corriendo; ++k) 
    {
        if (!dormirHasta(k * PERIODO_CREACION)) break;
        lock_guard<mutex> lk(mtx);
        if (!corriendo) break;
        if (!crearArchivo()) break;          
    }
}

void Simulador::hiloEliminador()
{
    for (int k = 0; corriendo; ++k) 
    {
        if (!dormirHasta(INICIO_EVENTOS + k * PERIODO_ELIMINAR)) break;
        lock_guard<mutex> lk(mtx);
        if (!corriendo) break;
        eliminarArchivo();
    }
}

void Simulador::hiloAccesos()
{
    for (int k = 0; corriendo; ++k)
      {
        if (!dormirHasta(INICIO_EVENTOS + k * PERIODO_ACCESO)) break;
        lock_guard<mutex> lk(mtx);
        if (!corriendo) break;
        accederArchivo();
    }
}

void Simulador::ejecutar()
{
    cout << "\n=============================================================\n"
         << " Simulacion de asignacion " << nombreMetodo(par.metodo) << "\n"
         << "  Disco: " << par.discoMB << " MB | Bloque: " << par.bloqueKB << " KB | "
         << "Bloques: " << disco.nBloques << "\n"
         << "  Archivos entre " << par.minKB << " KB y " << par.maxKB << " KB | "
         << "Puntero: " << TAM_PUNTERO << " B";
    if (par.escala != 1.0) cout << " | Escala de tiempo: x" << par.escala;
    cout << "\n=============================================================\n";
    if (disco.nBloques <= 256)
        cout << "Leyenda del mapa: '.' libre, letra = archivo, '#' = bloque indice\n";

    t0 = Reloj::now();
    thread tc(&Simulador::hiloCreador, this);
    thread te(&Simulador::hiloEliminador, this);
    thread ta(&Simulador::hiloAccesos, this);
    tc.join();
    te.join();
    ta.join();
    imprimirEstadisticas();
}

void Simulador::imprimirEstadisticas() 
{
    const long long B = disco.tamBloque;
    int ocupados = disco.nBloques - disco.libres;
    int bloquesIndice = 0;
    long long bytesUtiles = 0, bytesPunteros = 0;
    for (auto &[id, a] : archivos)
      {
        bloquesIndice += (int)a.bloquesIndice.size();
        bytesUtiles += a.tamBytes;
        bytesPunteros += a.bytesPunteros;
    }
    long long bytesAsignados = (long long)ocupados * B;
    long long fragInterna = bytesAsignados - bytesUtiles - bytesPunteros;

    Fragmentacion f = disco.calcularFragmentacion();

    auto pct = [](double a, double b) { return b > 0 ? 100.0 * a / b : 0.0; };
    cout << fixed << setprecision(2);
    cout << "\n=============================================================\n"
         << " FIN DE LA SIMULACION (t=" << tiempo() << " s)\n"
         << " Motivo: " << motivoTermino << "\n"
         << "   (archivo que no se pudo crear: " << tamFallido / 1024.0 << " KB)\n"
         << "=============================================================\n";
    if (disco.nBloques <= 1024) cout << " Mapa final del disco:\n" << disco.mapa();
    cout << "\n Utilizacion del disco\n"
         << "   Bloques ocupados        : " << ocupados << " / " << disco.nBloques
         << " (" << pct(ocupados, disco.nBloques) << "%)\n"
         << "   Bloques libres          : " << disco.libres << "\n";
    if (par.metodo == Metodo::INDEXADA)
        cout << "   Bloques indice          : " << bloquesIndice << "\n";
    cout << "   Datos utiles almacenados: " << bytesUtiles / 1024.0 << " KB ("
         << pct(bytesUtiles, (double)disco.nBloques * B) << "% de la capacidad)\n"
         << "   Espacio en punteros     : " << bytesPunteros / 1024.0 << " KB\n"
         << "   Fragmentacion interna   : " << fragInterna / 1024.0 << " KB ("
         << pct(fragInterna, bytesAsignados) << "% del espacio asignado)\n"
         << "\n Archivos\n"
         << "   Creados                 : " << creados << "\n"
         << "   Eliminados              : " << eliminados << "\n"
         << "   En disco al terminar    : " << archivos.size() << "\n"
         << "\n Fragmentacion externa\n"
         << "   Final                   : " << f.porcentaje << "% (" << f.huecos
         << " huecos, hueco mayor = " << f.huecoMayor << " bloques)\n"
         << "   Promedio                : " << (muestrasFrag ? sumaFrag / muestrasFrag : 0.0)
         << "% (" << muestrasFrag << " muestras)\n"
         << "   Maxima                  : " << fragMaxima << "%\n";
    if (par.metodo != Metodo::CONTIGUA)
        cout << "   (en " << nombreMetodo(par.metodo) << " cualquier bloque libre sirve, "
             << "por lo que la fragmentacion externa no impide asignar)\n";
    cout << "\n Accesos\n"
         << "   Accesos simulados       : " << accesosRealizados << "\n"
         << "   Promedio de lecturas    : "
         << (accesosRealizados ? (double)accesosTotales / accesosRealizados : 0.0)
         << " accesos por localizacion\n"
         << "=============================================================\n";
}

bool leerEntero(const string &s, long long &out)
{
    try 
      {
        size_t idx;
        long long v = stoll(s, &idx);
        while (idx < s.size() && isspace((unsigned char)s[idx])) ++idx;
        if (idx != s.size()) return false;
        out = v;
        return true;
    } 
    catch (...) 
      {
        return false;
    }
}

bool leerMetodo(string s, Metodo &m)
{
    transform(s.begin(), s.end(), s.begin(), ::tolower);
    s.erase(remove_if(s.begin(), s.end(), ::isspace), s.end());
    if (s == "contigua" || s == "c" || s == "1") m = Metodo::CONTIGUA;
    else if (s == "enlazada" || s == "e" || s == "2") m = Metodo::ENLAZADA;
    else if (s == "indexada" || s == "i" || s == "3") m = Metodo::INDEXADA;
    else return false;
    return true;
}

string validar(const Parametros &p) 
{
    if (p.discoMB <= 0) return "el tamano del disco debe ser > 0 MB";
    if (p.discoMB > 1024 * 1024) return "el tamano del disco no puede superar 1 TB (1048576 MB)";
    if (p.bloqueKB <= 0) return "el tamano de bloque debe ser > 0 KB";
    if (p.bloqueKB > 1024 * 1024) return "el tamano de bloque es demasiado grande";
    if (p.bloqueKB * 1024 > p.discoMB * 1024 * 1024)
        return "el bloque no puede ser mas grande que el disco";
    long long nBloques = (p.discoMB * 1024) / p.bloqueKB;
    if (nBloques < 2) return "el disco debe tener al menos 2 bloques";
    if (nBloques > 50000000) return "demasiados bloques (max 50 millones); aumente el tamano de bloque";
    if (p.minKB <= 0) return "el tamano minimo de archivo debe ser > 0 KB";
    if (p.maxKB < p.minKB) return "el tamano maximo debe ser >= al minimo";
    if (p.maxKB > p.discoMB * 1024) return "el tamano maximo de archivo no puede superar el disco";
    if (p.escala <= 0) return "la escala de tiempo debe ser > 0";
    return "";
}

void uso(const char *prog) 
{
    cerr << "Uso:\n"
         << "  " << prog << "                         (modo interactivo)\n"
         << "  " << prog << " <discoMB> <bloqueKB> <contigua|enlazada|indexada> <minKB> <maxKB> [escala]\n"
         << "Ejemplo:\n  " << prog << " 1 4 contigua 8 64\n";
}

long long preguntarEntero(const string &msg, long long minimo, long long maximo)
{
    while (true)
      {
        cout << msg;
        string linea;
        if (!getline(cin, linea)) { cerr << "\nEntrada terminada.\n"; exit(1); }
        long long v;
        if (!leerEntero(linea, v)) cout << "  -> Debe ingresar un numero entero.\n";
        else if (v < minimo || v > maximo)
            cout << "  -> Valor fuera de rango [" << minimo << ", " << maximo << "].\n";
        else return v;
    }
}

Parametros pedirInteractivo()
{
    Parametros p;
    cout << "=== Simulador de asignacion de archivos ===\n";
    while (true)
      {
        p.discoMB = preguntarEntero("Tamano del disco (MB): ", 1, 1024 * 1024);
        p.bloqueKB = preguntarEntero("Tamano de bloque (KB): ", 1, 1024 * 1024);
        while (true) 
        {
            cout << "Mecanismo de asignacion (1=contigua, 2=enlazada, 3=indexada): ";
            string linea;
            if (!getline(cin, linea)) { cerr << "\nEntrada terminada.\n"; exit(1); }
            if (leerMetodo(linea, p.metodo)) break;
            cout << "  -> Opcion invalida.\n";
        }
        p.minKB = preguntarEntero("Tamano minimo de archivo (KB): ", 1, p.discoMB * 1024);
        p.maxKB = preguntarEntero("Tamano maximo de archivo (KB): ", p.minKB, p.discoMB * 1024);
        string err = validar(p);
        if (err.empty()) return p;
        cout << "  -> Parametros invalidos: " << err << ". Intente de nuevo.\n\n";
    }
}

int main(int argc, char *argv[]) 
{
    Parametros p;
    if (argc == 1) 
    {
        p = pedirInteractivo();
    }
    else if (argc == 6 || argc == 7) 
    {
        if (!leerEntero(argv[1], p.discoMB) || !leerEntero(argv[2], p.bloqueKB) ||
            !leerMetodo(argv[3], p.metodo) || !leerEntero(argv[4], p.minKB) ||
            !leerEntero(argv[5], p.maxKB)) {
            cerr << "Error: argumentos con formato invalido.\n";
            uso(argv[0]);
            return 1;
        }
        if (argc == 7) 
        {
            try { p.escala = stod(argv[6]); } catch (...) { p.escala = -1; }
        }
        string err = validar(p);
        if (!err.empty()) 
        {
            cerr << "Error: " << err << ".\n";
            uso(argv[0]);
            return 1;
        }
    }
    else
    {
        uso(argv[0]);
        return 1;
    }

    Simulador sim(p);
    sim.ejecutar();
    return 0;
}
