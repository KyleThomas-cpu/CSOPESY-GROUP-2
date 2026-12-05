#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#include <iostream>
#include <fstream>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include <map>
#include <vector>
#include <algorithm>
#include "scheduler.h"
#include "config.h"
#include "process.h"
#include "report.h"

#define RESET   "\033[0m"
#define RED     "\033[31m"
#define GREEN   "\033[32m"
#define YELLOW  "\033[33m"
#define BLUE    "\033[34m"
#define MAGENTA "\033[35m"
#define CYAN    "\033[36m"
#define WHITE   "\033[37m"


using namespace std;
void start(){
    time_t t = time(nullptr);
    tm* now = localtime(&t);
    char buffer[80];
    strftime(buffer, sizeof(buffer), "%Y-%m-%d", now);
    cout << RESET;
    cout << R"(
   _____ ____   ___  ____  _____ ____ __   __
  / ____/ ___| / _ \|  _ \| ____/ ___|\ \ / /
 | |    \___ \| | | | |_) |  _| \___ \ \ V /
 | |___  ___) | |_| |  __/| |___ ___) | | |
  \_____|____/ \___/|_|   |_____|____/  |_|
)";
    cout << GREEN
        <<"Hello, Welcome to CSOPESY Emulator!\n";
    cout << BLUE
        <<"Developers:\nGo, John William\nGutierrez, Michael Luis\nTiu, Kyle Thomas\nZerna, Ronin\n\n"; 
    cout << YELLOW
        <<"Type 'exit' to quit, 'clear' to clear the screen\n";
    cout << RED    
        <<"** IMPORTANT: Type 'initialize' to load config and start system **\n";
    cout << YELLOW 
        << "Current Date: " << buffer << '\n';
    cout << RESET;
}

void clearScreen() {
    cout << "\033[2J\033[H";   
}

void printProcessInfo(const Process& p){
    cout << "Process name: " << p.name << "\n";
    cout << "ID: " << p.uniqueId << "\n";
    cout << "Logs:\n";
    for(const auto& l : p.logs) cout << l << "\n";
    cout << "\n";
    if(p.isFinished()){
        cout << "Finished!\n";
    }else{
        cout << "Current instruction line: " << p.executed << "\n";
        cout << "Lines of code: " << p.totalInstructions << "\n";
    }
}

void processScreen(Scheduler& s, const string& name){
    Process p;
    if(!s.snapshot(name, p)){
        cout << "Process " << name << " not found.\n";
        return;
    }
    clearScreen();
    printProcessInfo(p);
    string line;

    while(true){
        cout << "\nroot:\\> ";
        if(!getline(cin, line)) return;

        if(line == "exit") return;

        if(line == "process-smi"){
            if(s.snapshot(name, p)) printProcessInfo(p);
        } else {
            cout << "Unknown command.\n";
        }
    }
}
static bool validMemSize(const string& tok, uint32_t& out) {
    if (tok.empty() || !all_of(tok.begin(), tok.end(),
        [](unsigned char c){ return isdigit(c); })) return false;
    unsigned long long v;
    try { v = stoull(tok); } catch (...) { return false; }
    if (v < 64 || v > 65536 || (v & (v - 1))) return false;   // 2^6..2^16, power of 2
    out = static_cast<uint32_t>(v);
    return true;
}

int main() {
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(hOut, &mode)) SetConsoleMode(hOut, mode | 0x0004);  
#endif
    Config cfg;
    Scheduler s;
    bool initialized = false;
    string line;
    start();

    while (true) {
        cout << "root:\\> ";
        if (!getline(cin, line)) break;

        istringstream iss(line);
        string cmd;
        if (!(iss >> cmd)) continue;

        if (cmd == "exit") break;

        if (!initialized) {
            if (cmd == "initialize") {
                string error;
                Config temp;
                if (loadConfig("config.txt", temp, error)) {
                    cfg = temp;
                    s.init(cfg);
                    initialized = true;
                    cout << "Initialized: " << cfg.numOfCpu << " CPU(s), scheduler="
                         << cfg.scheduler << "\n";
                } else {
                    cout << "Initialization failed: " << error << "\n";
                }
            } else {
                cout << "user must run the initialize command first\n";
            }
            continue;
        }

        if (cmd == "initialize") {
            cout << "Already initialized.\n";
        } else if (cmd == "screen") {
            string flag, name, sizeTok;
            iss >> flag >> name;
            uint32_t size = 0;
        
    if (flag == "-s") {
        iss >> sizeTok;
        if (name.empty() || sizeTok.empty()) {
            cout << "Usage: screen -s <name> <memory_size>\n";
        } else if (!validMemSize(sizeTok, size)) {
            cout << "invalid memory allocation\n";
        } else if (!s.createProcess(name, size)) {
            cout << "Process " << name << " already exists.\n";
        } else {
            processScreen(s, name);
            clearScreen();
            start();
        }
    } else if (flag == "-c") {
        iss >> sizeTok;
        string rest;
        getline(iss, rest);
        size_t a = rest.find('"'), b = rest.rfind('"');

        if (name.empty() || sizeTok.empty() || a == string::npos || a == b) {
            cout << "Usage: screen -c <name> <memory_size> \"<instructions>\"\n";
        } else if (!validMemSize(sizeTok, size)) {
            cout << "invalid memory allocation\n";
        } else {
            vector<Instruction> prog;
            string body = rest.substr(a + 1, b - a - 1);
            if (!parseInstructions(body, prog) || prog.empty() || prog.size() > 50) {
                cout << "invalid command\n";
            } else if (!s.createProcess(name, size, std::move(prog))) {
                cout << "Process " << name << " already exists.\n";
            } else {
                processScreen(s, name);
                clearScreen();
                start();
            }
        }

    } else if (flag == "-r") {
        Process p;
        if (name.empty()) {
            cout << "Usage: screen -r <name>\n";
        } else if (!s.snapshot(name, p)) {
            cout << "Process " << name << " not found.\n";
        } else if (p.violated) {                      // must come before isFinished()
            cout << "Process " << name << " shut down due to memory access violation "
                 << "error that occurred at " << p.violationTime << ". 0x"
                 << hex << p.violatedAdd << dec << " invalid.\n";
        } else if (p.isFinished()) {
            cout << "Process " << name << " not found.\n";
        } else {
            processScreen(s, name);
            clearScreen();
            start();
        }

    } else if (flag == "-ls") {
        cout << s.report();
    } else {
        cout << "Usage: screen -s <n> <size> | screen -c <n> <size> \"<ins>\" | screen -r <n> | screen -ls\n";
    }
        } else if (cmd == "scheduler-start" || cmd == "scheduler-test") {
            if (s.isGenerating()) cout << "Scheduler is already generating processes.\n";
            else { s.startGenerating(); cout << "Scheduler started: generating dummy processes.\n"; }
        } else if (cmd == "scheduler-stop") {
            if (!s.isGenerating()) cout << "Scheduler is not generating processes.\n";
            else { s.stopGenerating(); cout << "Scheduler stopped: no longer generating processes.\n"; }
        } else if (cmd == "report-util") {
            ofstream f("csopesy-log.txt");
            if (!f) {
                cout << "Could not write csopesy-log.txt\n";
            } else {
                f << s.report();
                f.close();
                cout << "Report generated at "
                     << std::filesystem::absolute("csopesy-log.txt").string() << "!\n";
            }
        } else if (cmd == "process-smi") {
            cout << s.processSmi();
        } else if (cmd == "vmstat") {
            cout << s.vmstat();
        } else if (cmd == "clear") {
            clearScreen();
            start();
        } else {
            cout << "Wrong input\n";
        }
    }
    s.shutdown();
    return 0;
}
