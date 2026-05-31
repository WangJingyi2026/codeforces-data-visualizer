#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <curl/curl.h>  
#include "cJSON.h"
// 强制设置Windows控制台为UTF-8编码，解决中文乱码
#ifdef _WIN32
#include <windows.h>
static void set_console_utf8() {
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
}
#endif
// ========================= 数据结构定义 =========================
typedef struct {
    char *handle;
    char *avatar;
    int rating;
    char title[32];
    int maxRating;
    int contestCount;
    int recent180Count;
    int recent180MaxRating;
} UserSummary;

typedef struct {
    int contestId;
    char *name;
    time_t startTime;
    time_t endTime;
    int oldRating;
    int newRating;
    int rank;
    int score;
    char **problemScores;
    int problemCount;
    int upsolvedCount;
    char **upsolvedProblems;
} ContestRecord;

typedef struct {
    int contestId;
    char index[8];
    int rating;
    time_t submitTime;
} SolvedProblem;

// ========================= CURL 回调函数 =========================
struct MemoryStruct {
    char *memory;
    size_t size;
};

static size_t WriteMemoryCallback(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t realsize = size * nmemb;
    struct MemoryStruct *mem = (struct MemoryStruct *)userp;
    char *ptr = realloc(mem->memory, mem->size + realsize + 1);
    if (!ptr) return 0;
    mem->memory = ptr;
    memcpy(&(mem->memory[mem->size]), contents, realsize);
    mem->size += realsize;
    mem->memory[mem->size] = 0;
    return realsize;
}
char *fetch_url(const char *url) {
    CURL *curl = curl_easy_init();
    struct MemoryStruct chunk = {0};
    chunk.memory = malloc(1);
    chunk.size = 0;

    if (curl) {
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteMemoryCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);
        
        // 加长超时到300秒，适配校园网
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 300L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);

        // 跳过SSL证书验证，解决证书错误
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

        CURLcode res = curl_easy_perform(curl);
        if (res != CURLE_OK) {
            fprintf(stderr, "curl failed: %s\n", curl_easy_strerror(res));
            free(chunk.memory);
            chunk.memory = NULL;
        }
        curl_easy_cleanup(curl);
    }
    return chunk.memory;
}


// ========================= 辅助工具函数 =========================
const char *rating_color(int rating) {
    if (rating < 1200) return "#CCCCCC";
    if (rating < 1400) return "#77FF77";
    if (rating < 1600) return "#77DDBB";
    if (rating < 1900) return "#AAAAFF";
    if (rating < 2100) return "#FF88FF";
    if (rating < 2300) return "#FFCC88";
    if (rating < 2400) return "#FFBB55";
    if (rating < 2600) return "#FF7777";
    if (rating < 3000) return "#FF3333";
    return "#AA0000";
}

const char *rating_title(int rating) {
    if (rating < 1200) return "Newbie";
    if (rating < 1400) return "Pupil";
    if (rating < 1600) return "Specialist";
    if (rating < 1900) return "Expert";
    if (rating < 2100) return "Candidate Master";
    if (rating < 2300) return "Master";
    if (rating < 2400) return "International Master";
    if (rating < 2600) return "Grandmaster";
    if (rating < 3000) return "International Grandmaster";
    return "Legendary Grandmaster";
}

void time_to_str(time_t t, char *buf, size_t bufsz) {
    struct tm *tm = localtime(&t);
    strftime(buf, bufsz, "%Y-%m-%d", tm);
}

int is_recent_180(time_t t) {
    time_t now = time(NULL);
    return (now - t) <= 180 * 24 * 3600;
}

// 获取比赛结束时间映射（用于补题统计）
int get_contest_end_times(int **ids, time_t **endTimes, int *count) {
    char *json = fetch_url("https://codeforces.com/api/contest.list?gym=false");
    if (!json) return -1;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) return -1;
    cJSON *status = cJSON_GetObjectItem(root, "status");
    if (!status || strcmp(status->valuestring, "OK") != 0) {
        cJSON_Delete(root);
        return -1;
    }
    cJSON *result = cJSON_GetObjectItem(root, "result");
    if (!result || !cJSON_IsArray(result)) {
        cJSON_Delete(root);
        return -1;
    }
    int n = cJSON_GetArraySize(result);
    *ids = malloc(n * sizeof(int));
    *endTimes = malloc(n * sizeof(time_t));
    *count = 0;
    for (int i = 0; i < n; i++) {
        cJSON *item = cJSON_GetArrayItem(result, i);
        cJSON *id = cJSON_GetObjectItem(item, "id");
        cJSON *start = cJSON_GetObjectItem(item, "startTimeSeconds");
        cJSON *duration = cJSON_GetObjectItem(item, "durationSeconds");
        if (id && start && duration) {
            (*ids)[*count] = id->valueint;
            (*endTimes)[*count] = start->valueint + duration->valueint;
            (*count)++;
        }
    }
    cJSON_Delete(root);
    return 0;
}

time_t get_end_time(int contestId, int *ids, time_t *endTimes, int cnt) {
    for (int i = 0; i < cnt; i++) {
        if (ids[i] == contestId) return endTimes[i];
    }
    return 0;
}

// ========================= API 核心功能 =========================
int fetch_user_info(const char *handle, UserSummary *user) {
    char url[256];
    snprintf(url, sizeof(url), "https://codeforces.com/api/user.info?handles=%s", handle);
    char *json = fetch_url(url);
    if (!json) return -1;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) return -1;
    cJSON *status = cJSON_GetObjectItem(root, "status");
    if (!status || strcmp(status->valuestring, "OK") != 0) {
        cJSON_Delete(root);
        return -1;
    }
    cJSON *result = cJSON_GetObjectItem(root, "result");
    if (result && cJSON_IsArray(result) && cJSON_GetArraySize(result) > 0) {
        cJSON *user_json = cJSON_GetArrayItem(result, 0);
        cJSON *rating = cJSON_GetObjectItem(user_json, "rating");
        cJSON *maxRating = cJSON_GetObjectItem(user_json, "maxRating");
        cJSON *titlePhoto = cJSON_GetObjectItem(user_json, "titlePhoto");
        user->rating = rating ? rating->valueint : 0;
        user->maxRating = maxRating ? maxRating->valueint : 0;
        user->avatar = titlePhoto && titlePhoto->valuestring ? strdup(titlePhoto->valuestring) : strdup("");
        strcpy(user->title, rating_title(user->rating));
    } else {
        cJSON_Delete(root);
        return -1;
    }
    cJSON_Delete(root);
    return 0;
}

ContestRecord *fetch_user_rating(const char *handle, UserSummary *user, int *out_count) {
    char url[256];
    snprintf(url, sizeof(url), "https://codeforces.com/api/user.rating?handle=%s", handle);
    char *json = fetch_url(url);
    if (!json) return NULL;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) return NULL;
    cJSON *status = cJSON_GetObjectItem(root, "status");
    if (!status || strcmp(status->valuestring, "OK") != 0) {
        cJSON_Delete(root);
        return NULL;
    }
    cJSON *result = cJSON_GetObjectItem(root, "result");
    if (!result || !cJSON_IsArray(result)) {
        cJSON_Delete(root);
        return NULL;
    }
    int n = cJSON_GetArraySize(result);
    ContestRecord *records = calloc(n, sizeof(ContestRecord));
    int recent180_cnt = 0;
    int recent180_max = 0;
    for (int i = 0; i < n; i++) {
        cJSON *item = cJSON_GetArrayItem(result, i);
        cJSON *contestId = cJSON_GetObjectItem(item, "contestId");
        cJSON *contestName = cJSON_GetObjectItem(item, "contestName");
        cJSON *rank = cJSON_GetObjectItem(item, "rank");
        cJSON *oldRating = cJSON_GetObjectItem(item, "oldRating");
        cJSON *newRating = cJSON_GetObjectItem(item, "newRating");
        cJSON *ratingUpdateTimeSeconds = cJSON_GetObjectItem(item, "ratingUpdateTimeSeconds");
        records[i].contestId = contestId->valueint;
        records[i].name = strdup(contestName->valuestring);
        records[i].rank = rank->valueint;
        records[i].oldRating = oldRating->valueint;
        records[i].newRating = newRating->valueint;
        records[i].startTime = ratingUpdateTimeSeconds->valueint;
        records[i].endTime = 0;
        records[i].problemScores = NULL;
        records[i].problemCount = 0;
        records[i].upsolvedCount = 0;
        records[i].upsolvedProblems = NULL;
        records[i].score = 0;

        if (is_recent_180(records[i].startTime)) {
            recent180_cnt++;
            if (records[i].newRating > recent180_max) recent180_max = records[i].newRating;
        }
    }
    user->contestCount = n;
    user->recent180Count = recent180_cnt;
    user->recent180MaxRating = recent180_max;
    *out_count = n;
    cJSON_Delete(root);
    return records;
}

void fetch_contest_standings(int contestId, const char *handle, ContestRecord *record) {
    char url[512];
    snprintf(url, sizeof(url), "https://codeforces.com/api/contest.standings?contestId=%d&handles=%s&showUnofficial=false", contestId, handle);
    char *json = fetch_url(url);
    if (!json) return;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) return;
    cJSON *status = cJSON_GetObjectItem(root, "status");
    if (!status || strcmp(status->valuestring, "OK") != 0) {
        cJSON_Delete(root);
        return;
    }
    cJSON *result = cJSON_GetObjectItem(root, "result");
    if (!result) { cJSON_Delete(root); return; }
    cJSON *rows = cJSON_GetObjectItem(result, "rows");
    if (!rows || !cJSON_IsArray(rows) || cJSON_GetArraySize(rows) == 0) {
        cJSON_Delete(root);
        return;
    }
    cJSON *row = cJSON_GetArrayItem(rows, 0);
    cJSON *problemResults = cJSON_GetObjectItem(row, "problemResults");
    if (problemResults && cJSON_IsArray(problemResults)) {
        int sz = cJSON_GetArraySize(problemResults);
        record->problemCount = sz;
        record->problemScores = malloc(sz * sizeof(char *));
        int total = 0;
        for (int i = 0; i < sz; i++) {
            cJSON *pr = cJSON_GetArrayItem(problemResults, i);
            cJSON *points = cJSON_GetObjectItem(pr, "points");
            double pts = points ? points->valuedouble : 0.0;
            total += (int)pts;
            char buf[32];
            snprintf(buf, sizeof(buf), "%.0f", pts);
            record->problemScores[i] = strdup(buf);
        }
        record->score = total;
    }
    cJSON_Delete(root);
}

void analyze_upsolves(const char *handle, ContestRecord *records, int rec_cnt, int *contestIds, time_t *endTimes, int endCnt) {
    char url[256];
    snprintf(url, sizeof(url), "https://codeforces.com/api/user.status?handle=%s&from=1&count=2000", handle);
    char *json = fetch_url(url);
    if (!json) return;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) return;
    cJSON *status = cJSON_GetObjectItem(root, "status");
    if (!status || strcmp(status->valuestring, "OK") != 0) {
        cJSON_Delete(root);
        return;
    }
    cJSON *result = cJSON_GetObjectItem(root, "result");
    if (!result || !cJSON_IsArray(result)) {
        cJSON_Delete(root);
        return;
    }
    int n = cJSON_GetArraySize(result);
    for (int i = 0; i < rec_cnt; i++) {
        time_t end = get_end_time(records[i].contestId, contestIds, endTimes, endCnt);
        if (end == 0) continue;
        char **ok_in_contest = NULL;
        int ok_count = 0;
        for (int j = 0; j < n; j++) {
            cJSON *sub = cJSON_GetArrayItem(result, j);
            cJSON *verdict = cJSON_GetObjectItem(sub, "verdict");
            if (!verdict || strcmp(verdict->valuestring, "OK") != 0) continue;
            cJSON *problem = cJSON_GetObjectItem(sub, "problem");
            if (!problem) continue;
            cJSON *p_contestId = cJSON_GetObjectItem(problem, "contestId");
            if (!p_contestId || p_contestId->valueint != records[i].contestId) continue;
            cJSON *p_index = cJSON_GetObjectItem(problem, "index");
            if (!p_index) continue;
            cJSON *creationTime = cJSON_GetObjectItem(sub, "creationTimeSeconds");
            if (!creationTime) continue;
            if (creationTime->valueint <= end) {
                ok_in_contest = realloc(ok_in_contest, (ok_count + 1) * sizeof(char *));
                ok_in_contest[ok_count++] = strdup(p_index->valuestring);
            }
        }
        char **upsolved = NULL;
        int upsolved_cnt = 0;
        for (int j = 0; j < n; j++) {
            cJSON *sub = cJSON_GetArrayItem(result, j);
            cJSON *verdict = cJSON_GetObjectItem(sub, "verdict");
            if (!verdict || strcmp(verdict->valuestring, "OK") != 0) continue;
            cJSON *problem = cJSON_GetObjectItem(sub, "problem");
            if (!problem) continue;
            cJSON *p_contestId = cJSON_GetObjectItem(problem, "contestId");
            if (!p_contestId || p_contestId->valueint != records[i].contestId) continue;
            cJSON *p_index = cJSON_GetObjectItem(problem, "index");
            if (!p_index) continue;
            cJSON *creationTime = cJSON_GetObjectItem(sub, "creationTimeSeconds");
            if (!creationTime) continue;
            if (creationTime->valueint > end) {
                int already = 0;
                for (int k = 0; k < ok_count; k++) {
                    if (strcmp(ok_in_contest[k], p_index->valuestring) == 0) {
                        already = 1;
                        break;
                    }
                }
                if (!already) {
                    int dup = 0;
                    for (int k = 0; k < upsolved_cnt; k++) {
                        if (strcmp(upsolved[k], p_index->valuestring) == 0) {
                            dup = 1;
                            break;
                        }
                    }
                    if (!dup) {
                        upsolved = realloc(upsolved, (upsolved_cnt + 1) * sizeof(char *));
                        upsolved[upsolved_cnt++] = strdup(p_index->valuestring);
                    }
                }
            }
        }
        records[i].upsolvedCount = upsolved_cnt;
        records[i].upsolvedProblems = upsolved;
        for (int k = 0; k < ok_count; k++) free(ok_in_contest[k]);
        free(ok_in_contest);
    }
    cJSON_Delete(root);
}

SolvedProblem *get_solved_problems(const char *handle, int *out_count) {
    char url[256];
    snprintf(url, sizeof(url), "https://codeforces.com/api/user.status?handle=%s&from=1&count=5000", handle);
    char *json = fetch_url(url);
    if (!json) return NULL;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) return NULL;
    cJSON *status = cJSON_GetObjectItem(root, "status");
    if (!status || strcmp(status->valuestring, "OK") != 0) {
        cJSON_Delete(root);
        return NULL;
    }
    cJSON *result = cJSON_GetObjectItem(root, "result");
    if (!result || !cJSON_IsArray(result)) {
        cJSON_Delete(root);
        return NULL;
    }
    int n = cJSON_GetArraySize(result);
    SolvedProblem *solved = malloc(n * sizeof(SolvedProblem));
    int cnt = 0;
    for (int i = 0; i < n; i++) {
        cJSON *sub = cJSON_GetArrayItem(result, i);
        cJSON *verdict = cJSON_GetObjectItem(sub, "verdict");
        if (!verdict || strcmp(verdict->valuestring, "OK") != 0) continue;
        cJSON *problem = cJSON_GetObjectItem(sub, "problem");
        if (!problem) continue;
        cJSON *contestId = cJSON_GetObjectItem(problem, "contestId");
        cJSON *index = cJSON_GetObjectItem(problem, "index");
        cJSON *rating = cJSON_GetObjectItem(problem, "rating");
        cJSON *creationTime = cJSON_GetObjectItem(sub, "creationTimeSeconds");
        if (!contestId || !index || !creationTime) continue;
        int dup = 0;
        for (int j = 0; j < cnt; j++) {
            if (solved[j].contestId == contestId->valueint && strcmp(solved[j].index, index->valuestring) == 0) {
                dup = 1;
                break;
            }
        }
        if (dup) continue;
        solved[cnt].contestId = contestId->valueint;
        strncpy(solved[cnt].index, index->valuestring, 7);
        solved[cnt].rating = rating ? rating->valueint : 0;
        solved[cnt].submitTime = creationTime->valueint;
        cnt++;
    }
    *out_count = cnt;
    cJSON_Delete(root);
    return solved;
}

// ========================= HTML 可视化生成 =========================
void generate_user_page(const char *handle, UserSummary *user, ContestRecord *records, int rec_cnt, SolvedProblem *solved, int solved_cnt) {
    char filename[256];
    snprintf(filename, sizeof(filename), "user_%s.html", handle);
    FILE *fp = fopen(filename, "w");
    if (!fp) return;

    fprintf(fp,
        "<!DOCTYPE html>\n"
        "<html>\n<head>\n"
        "<meta charset='UTF-8'>\n"
        "<title>%s - Codeforces 比赛分析报告</title>\n"
        "<script src='https://cdn.jsdelivr.net/npm/echarts@5.4.3/dist/echarts.min.js'></script>\n"
        "<style>\n"
        "body { font-family: 'Segoe UI', Arial, sans-serif; margin: 20px; background: #f0f2f5; }\n"
        ".container { max-width: 1400px; margin: auto; background: white; padding: 20px; border-radius: 15px; box-shadow: 0 0 15px rgba(0,0,0,0.1); }\n"
        ".user-card { display: flex; align-items: center; gap: 25px; background: linear-gradient(135deg, #667eea 0%%, #764ba2 100%%); padding: 25px; border-radius: 20px; color: white; margin-bottom: 30px; }\n"
        ".avatar img { width: 100px; border-radius: 50%%; border: 4px solid white; }\n"
        ".info { flex: 1; }\n"
        ".info h1 { margin: 0; font-size: 32px; }\n"
        ".rating { font-weight: bold; font-size: 24px; }\n"
        ".stats { display: flex; gap: 20px; margin-top: 15px; flex-wrap: wrap; }\n"
        ".stat { background: rgba(255,255,255,0.2); padding: 8px 15px; border-radius: 30px; }\n"
        "table { border-collapse: collapse; width: 100%%; margin-top: 20px; background: white; border-radius: 10px; overflow: hidden; box-shadow: 0 0 10px rgba(0,0,0,0.05); }\n"
        "th, td { border: 1px solid #e0e0e0; padding: 10px; text-align: center; }\n"
        "th { background-color: #4CAF50; color: white; }\n"
        "tr:nth-child(even) { background-color: #f9f9f9; }\n"
        ".rating-cell { font-weight: bold; }\n"
        ".chart-container { width: 100%%; height: 400px; margin: 30px 0; }\n"
        ".button-group { text-align: center; margin-bottom: 20px; }\n"
        ".btn { background: #4CAF50; color: white; border: none; padding: 8px 20px; margin: 0 5px; border-radius: 20px; cursor: pointer; font-size: 14px; transition: 0.3s; }\n"
        ".btn:hover { background: #45a049; }\n"
        "footer { text-align: center; margin-top: 30px; color: #777; }\n"
        "</style>\n"
        "</head>\n<body>\n<div class='container'>\n",
        handle);

    fprintf(fp,
        "<div class='user-card'>\n"
        "<div class='avatar'><img src='%s' onerror='this.src=\"https://via.placeholder.com/100\"'></div>\n"
        "<div class='info'>\n"
        "<h1>%s <span style='color: %s;'>%s</span></h1>\n"
        "<div class='stats'>\n"
        "<div class='stat'>当前等级分: <strong>%d</strong></div>\n"
        "<div class='stat'>头衔: %s</div>\n"
        "<div class='stat'>总参赛: %d</div>\n"
        "<div class='stat'>最高等级分: %d</div>\n"
        "<div class='stat'>近180天参赛: %d</div>\n"
        "<div class='stat'>近180天最高分: %d</div>\n"
        "</div></div></div>\n",
        user->avatar, handle, rating_color(user->rating), user->title,
        user->rating, user->title, user->contestCount, user->maxRating,
        user->recent180Count, user->recent180MaxRating);

    // 等级分变化折线图
    fprintf(fp, "<h2>📈 等级分变化趋势</h2>\n<div id='ratingChart' class='chart-container'></div>\n");
    fprintf(fp, "<script>\n");
    fprintf(fp, "var ratingChart = echarts.init(document.getElementById('ratingChart'));\n");
    fprintf(fp, "ratingChart.setOption({\n");
    fprintf(fp, "  tooltip: { trigger: 'axis' },\n");
    fprintf(fp, "  xAxis: { type: 'category', data: [");
    for (int i = 0; i < rec_cnt; i++) {
        char date[16];
        time_to_str(records[i].startTime, date, sizeof(date));
        fprintf(fp, "'%s'%s", date, (i == rec_cnt - 1) ? "" : ",");
    }
    fprintf(fp, "] },\n");
    fprintf(fp, "  yAxis: { type: 'value', name: '等级分' },\n");
    fprintf(fp, "  series: [{ type: 'line', data: [");
    for (int i = 0; i < rec_cnt; i++) {
        fprintf(fp, "%d%s", records[i].newRating, (i == rec_cnt - 1) ? "" : ",");
    }
    fprintf(fp, "], smooth: true, lineStyle: { color: '#ff7300', width: 3 }, areaStyle: { opacity: 0.2 } }]\n});\n</script>\n");

    // 比赛记录表格
    fprintf(fp, "<h2>📋 比赛详细记录（按时间由近到远）</h2>\n");
    fprintf(fp, "<div style='overflow-x: auto;'>\n<table>\n");
    fprintf(fp, "<tr><th>赛事名称</th><th>比赛时间</th><th>赛前等级分</th><th>赛后等级分</th><th>排名</th><th>总分</th><th>各题分数</th><th>补题数量</th><th>补题详情</th></tr>\n");
    for (int i = rec_cnt - 1; i >= 0; i--) {
        ContestRecord *r = &records[i];
        char datebuf[32];
        time_to_str(r->startTime, datebuf, sizeof(datebuf));
        fprintf(fp, "<tr>");
        fprintf(fp, "<td>%s</td>", r->name);
        fprintf(fp, "<td>%s</td>", datebuf);
        fprintf(fp, "<td class='rating-cell' style='color:%s'>%d</td>", rating_color(r->oldRating), r->oldRating);
        fprintf(fp, "<td class='rating-cell' style='color:%s'>%d</td>", rating_color(r->newRating), r->newRating);
        fprintf(fp, "<td>%d</td>", r->rank);
        fprintf(fp, "<td>%d</td>", r->score);
        fprintf(fp, "<td style='max-width:200px; word-wrap:break-word;'>");
        for (int j = 0; j < r->problemCount; j++) {
            fprintf(fp, "%s ", r->problemScores[j]);
        }
        fprintf(fp, "</td>");
        fprintf(fp, "<td>%d</td>", r->upsolvedCount);
        fprintf(fp, "<td>");
        if (r->upsolvedProblems) {
            for (int j = 0; j < r->upsolvedCount; j++) {
                fprintf(fp, "%s ", r->upsolvedProblems[j]);
            }
        }
        fprintf(fp, "</td>");
        fprintf(fp, "</tr>\n");
    }
    fprintf(fp, "</table></div>\n");

    // 题目难度分布直方图（带时间段切换）
    fprintf(fp, "<h2>📊 通过题目难度分布</h2>\n");
    fprintf(fp, "<div class='button-group'>\n");
    fprintf(fp, "<button class='btn' onclick='updateHistogram(\"all\")'>全部</button>\n");
    fprintf(fp, "<button class='btn' onclick='updateHistogram(\"year\")'>最近一年</button>\n");
    fprintf(fp, "<button class='btn' onclick='updateHistogram(\"180\")'>最近180天</button>\n");
    fprintf(fp, "<button class='btn' onclick='updateHistogram(\"month\")'>最近1个月</button>\n");
    fprintf(fp, "</div>\n");
    fprintf(fp, "<div id='difficultyHist' class='chart-container'></div>\n");

    fprintf(fp, "<script>\n");
    fprintf(fp, "var solvedData = [\n");
    time_t now = time(NULL);
    for (int i = 0; i < solved_cnt; i++) {
        fprintf(fp, "{ rating: %d, time: %lld },\n", solved[i].rating, (long long)solved[i].submitTime);
    }
    fprintf(fp, "];\n");
    fprintf(fp, "var nowTime = %lld;\n", (long long)now);
    fprintf(fp, "function filterByDays(days) { if(days === 0) return solvedData; return solvedData.filter(p => (nowTime - p.time) <= days * 86400); }\n");
    fprintf(fp, "function buildHistogram(data) {\n");
    fprintf(fp, "  var ratingBuckets = {};\n");
    fprintf(fp, "  for(var i=0;i<data.length;i++) {\n");
    fprintf(fp, "    var r = data[i].rating;\n");
    fprintf(fp, "    if(r === 0) continue;\n");
    fprintf(fp, "    var bucket = Math.floor(r/200)*200;\n");
    fprintf(fp, "    ratingBuckets[bucket] = (ratingBuckets[bucket]||0)+1;\n");
    fprintf(fp, "  var categories = Object.keys(ratingBuckets).sort((a,b)=>a-b);\n");
    fprintf(fp, "  var values = categories.map(c => ratingBuckets[c]);\n");
    fprintf(fp, "  return { categories: categories.map(c => c+'~'+(parseInt(c)+199)), values: values };\n");
    fprintf(fp, "}\n");
    fprintf(fp, "var histChart = echarts.init(document.getElementById('difficultyHist'));\n");
    fprintf(fp, "function updateHistogram(range) {\n");
    fprintf(fp, "  var filtered;\n");
    fprintf(fp, "  if(range === 'all') filtered = solvedData;\n");
    fprintf(fp, "  else if(range === 'year') filtered = filterByDays(365);\n");
    fprintf(fp, "  else if(range === '180') filtered = filterByDays(180);\n");
    fprintf(fp, "  else if(range === 'month') filtered = filterByDays(30);\n");
    fprintf(fp, "  var hist = buildHistogram(filtered);\n");
    fprintf(fp, "  histChart.setOption({ title: { text: '题目难度分布 ('+range+')' }, tooltip: {}, xAxis: { type: 'category', data: hist.categories, name: '题目难度', axisLabel: { rotate: 45 } }, yAxis: { type: 'value', name: '通过数量' }, series: [{ type: 'bar', data: hist.values, itemStyle: { color: '#5470c6' } }] });\n");
    fprintf(fp, "}\n");
    fprintf(fp, "updateHistogram('all');\n");
    fprintf(fp, "</script>\n");

    fprintf(fp, "<footer>数据来源：Codeforces API | 生成时间：%s</footer>\n", ctime(&now));
    fprintf(fp, "</div></body></html>");
    fclose(fp);
    printf("✅ 生成页面: %s\n", filename);
}

// 多用户索引页面
void generate_index_page(char **handles, int handle_count, UserSummary *users) {
    FILE *fp = fopen("index.html", "w");
    if (!fp) return;
    fprintf(fp,
        "<!DOCTYPE html>\n<html>\n<head>\n<meta charset='UTF-8'>\n<title>Codeforces 用户分析系统</title>\n"
        "<style>\n"
        "body { font-family: Arial, sans-serif; margin: 30px; background: #e9ecef; }\n"
        ".container { max-width: 1200px; margin: auto; background: white; padding: 20px; border-radius: 15px; }\n"
        "h1 { text-align: center; color: #2c3e50; }\n"
        "table { width: 100%%; border-collapse: collapse; margin-top: 20px; }\n"
        "th, td { padding: 12px; text-align: center; border-bottom: 1px solid #ddd; }\n"
        "th { background-color: #2c3e50; color: white; }\n"
        "tr:hover { background-color: #f5f5f5; }\n"
        ".rating { font-weight: bold; }\n"
        "a { text-decoration: none; color: #3498db; font-weight: bold; }\n"
        "a:hover { text-decoration: underline; }\n"
        "</style>\n</head>\n<body>\n<div class='container'>\n"
        "<h1>🏆 Codeforces 用户分析系统</h1>\n"
        "<p style='text-align:center'>点击用户名查看详细比赛分析和可视化图表</p>\n"
        "<table>\n<tr><th>用户名</th><th>当前等级分</th><th>头衔</th><th>参赛次数</th><th>最高等级分</th><th>近180天参赛</th><th>近180天最高分</th></tr>\n");
    for (int i = 0; i < handle_count; i++) {
        UserSummary *u = &users[i];
        fprintf(fp, "<tr>");
        fprintf(fp, "<td><a href='user_%s.html'>%s</a></td>", handles[i], handles[i]);
        fprintf(fp, "<td class='rating' style='color:%s'>%d</td>", rating_color(u->rating), u->rating);
        fprintf(fp, "<td>%s</td>", u->title);
        fprintf(fp, "<td>%d</td>", u->contestCount);
        fprintf(fp, "<td class='rating' style='color:%s'>%d</td>", rating_color(u->maxRating), u->maxRating);
        fprintf(fp, "<td>%d</td>", u->recent180Count);
        fprintf(fp, "<td class='rating' style='color:%s'>%d</td>", rating_color(u->recent180MaxRating), u->recent180MaxRating);
        fprintf(fp, "</tr>\n");
    }
    fprintf(fp, "</table>\n</div>\n</body>\n</html>");
    fclose(fp);
    printf("✅ 生成主页: index.html\n");
}

// ========================= 主函数 =========================
int main(int argc, char **argv) {
    #ifdef _WIN32
    set_console_utf8();
    #endif
    curl_global_init(CURL_GLOBAL_ALL);

    char **handles = NULL;
    int handle_count = 0;

    if (argc == 2) {
        handles = malloc(sizeof(char *));
        handles[0] = strdup(argv[1]);
        handle_count = 1;
    } else if (argc == 3 && strcmp(argv[1], "-f") == 0) {
        FILE *f = fopen(argv[2], "r");
        if (!f) {
            fprintf(stderr, "无法打开文件 %s\n", argv[2]);
            return 1;
        }
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char *nl = strchr(line, '\n');
            if (nl) *nl = '\0';
            if (strlen(line) == 0) continue;
            handles = realloc(handles, (handle_count + 1) * sizeof(char *));
            handles[handle_count++] = strdup(line);
        }
        fclose(f);
    } else {
        fprintf(stderr, "用法: %s <user_handle>  或   %s -f userlist.txt\n", argv[0], argv[0]);
        return 1;
    }

    // 预先获取比赛结束时间映射
    int *contestIds = NULL;
    time_t *contestEndTimes = NULL;
    int endCnt = 0;
    get_contest_end_times(&contestIds, &contestEndTimes, &endCnt);

    UserSummary *users = calloc(handle_count, sizeof(UserSummary));

    for (int i = 0; i < handle_count; i++) {
        printf("🔍 正在处理用户: %s\n", handles[i]);
        if (fetch_user_info(handles[i], &users[i]) != 0) {
            fprintf(stderr, "❌ 获取用户 %s 基本信息失败\n", handles[i]);
            continue;
        }
        int rec_cnt;
        ContestRecord *recs = fetch_user_rating(handles[i], &users[i], &rec_cnt);
        if (recs) {
            // 填充比赛结束时间
            for (int j = 0; j < rec_cnt; j++) {
                recs[j].endTime = get_end_time(recs[j].contestId, contestIds, contestEndTimes, endCnt);
            }
            // 获取各题分数
            for (int j = 0; j < rec_cnt; j++) {
                fetch_contest_standings(recs[j].contestId, handles[i], &recs[j]);
            }
            // 分析补题情况
            analyze_upsolves(handles[i], recs, rec_cnt, contestIds, contestEndTimes, endCnt);
            // 获取通过的题目
            int solved_cnt;
            SolvedProblem *solved = get_solved_problems(handles[i], &solved_cnt);
            // 生成用户详情页
            generate_user_page(handles[i], &users[i], recs, rec_cnt, solved, solved_cnt);
            // 释放资源
            for (int j = 0; j < rec_cnt; j++) {
                free(recs[j].name);
                for (int k = 0; k < recs[j].problemCount; k++) free(recs[j].problemScores[k]);
                free(recs[j].problemScores);
                if (recs[j].upsolvedProblems) {
                    for (int k = 0; k < recs[j].upsolvedCount; k++) free(recs[j].upsolvedProblems[k]);
                    free(recs[j].upsolvedProblems);
                }
            }
            free(recs);
            free(solved);
        } else {
            fprintf(stderr, "❌ 获取用户 %s 比赛记录失败\n", handles[i]);
        }
        free(users[i].avatar);
    }

    if (handle_count > 1) {
        generate_index_page(handles, handle_count, users);
    }

    for (int i = 0; i < handle_count; i++) free(handles[i]);
    free(handles);
    free(users);
    free(contestIds);
    free(contestEndTimes);
    curl_global_cleanup();
    printf("🎉 所有任务完成！请打开生成的 HTML 文件查看。\n");
    return 0;
}