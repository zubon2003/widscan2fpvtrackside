#include "json_util.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

namespace ju {

std::string str(cJSON* obj, const char* key) {
    cJSON* it = obj ? cJSON_GetObjectItem(obj, key) : nullptr;
    return cJSON_IsString(it) ? it->valuestring : "";
}

const char* item(cJSON* arr, int i) {
    cJSON* it = cJSON_IsArray(arr) ? cJSON_GetArrayItem(arr, i) : nullptr;
    return cJSON_IsString(it) ? it->valuestring : "";
}

std::string quote(const std::string& s) {
    cJSON* j = cJSON_CreateString(s.c_str());
    std::string out = print(j);
    cJSON_Delete(j);
    return out.empty() ? "\"\"" : out;
}

std::string print(cJSON* j) {
    char* t = j ? cJSON_PrintUnformatted(j) : nullptr;
    std::string out = t ? t : "";
    cJSON_free(t);
    return out;
}

std::string lower(std::string s) {
    for (char& ch : s) ch = (char)tolower((unsigned char)ch);
    return s;
}

std::string formatTime(double millis) {
    long long ms = llround(millis);
    const char* sign = ms < 0 ? "-" : "";
    ms = llabs(ms);
    char b[32];
    snprintf(b, sizeof b, "%s%lld:%02lld.%03lld", sign, ms / 60000, (ms % 60000) / 1000, ms % 1000);
    return b;
}

}  // namespace ju
