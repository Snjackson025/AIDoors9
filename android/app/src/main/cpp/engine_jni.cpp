// JNI bridge: lets the Android app use the Call_Vars equation engine.
#include <jni.h>
#include <cctype>
#include <cstdlib>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include "AIEquationEngine.h"

namespace {
std::mutex g_lock;
AIEquationEngine* g_engine = nullptr;

bool ParseSolve(const std::string& text, std::string& goal, std::map<std::string, double>& vars) {
    std::istringstream in(text);
    std::string word;
    if (!(in >> word)) return false;
    for (auto& c : word) c = (char)tolower((unsigned char)c);
    if (word != "solve" && word != "/solve") return false;
    if (!(in >> goal)) return false;
    std::string token;
    while (in >> token) {
        size_t eq = token.find('=');
        if (eq == std::string::npos || eq == 0) return false;
        char* end = nullptr;
        double v = strtod(token.c_str() + eq + 1, &end);
        if (end == token.c_str() + eq + 1) return false;
        vars[token.substr(0, eq)] = v;
    }
    return true;
}

bool Reachable(const std::string& goal, std::map<std::string, double> vars, int depth = 0) {
    if (vars.count(goal)) return true;
    if (depth > 8) return false;
    for (auto& eq : g_engine->triangleLayer.equations) {
        if (eq.output != goal) continue;
        bool ok = true;
        for (auto& in : eq.inputs) if (!Reachable(in, vars, depth + 1)) { ok = false; break; }
        if (ok) return true;
    }
    return false;
}
}

// Returns the answer for "solve <goal> a=3 b=4", or "" when the text isn't a solve command.
extern "C" JNIEXPORT jstring JNICALL
Java_com_snjackson_callvars_NativeEngine_solve(JNIEnv* env, jclass, jstring jtext) {
    const char* chars = env->GetStringUTFChars(jtext, nullptr);
    std::string text = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(jtext, chars);

    std::lock_guard<std::mutex> g(g_lock);
    if (!g_engine) { g_engine = new AIEquationEngine(); g_engine->Initialize(); }
    std::string goal;
    std::map<std::string, double> vars;
    std::string out;
    if (ParseSolve(text, goal, vars)) {
        if (!Reachable(goal, vars)) {
            out = "I can't solve for " + goal + " with those values. Try: solve perimeter a=3 b=4.";
        } else {
            double r = g_engine->Solve(goal, vars);
            std::ostringstream s;
            s << goal << " equals " << r << ".";
            out = s.str();
        }
    }
    return env->NewStringUTF(out.c_str());
}
