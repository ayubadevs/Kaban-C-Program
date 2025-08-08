// kanban.cpp
// Simple Kanban-style Project Manager
// Single-file C++17 program, no external libs.
// Build: g++ -std=c++17 -O2 -o kanban kanban.cpp

#include <bits/stdc++.h>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <thread>
#include <atomic>
using namespace std;
namespace fs = std::filesystem;

// ---------------------- Utilities ----------------------
static inline string now_iso8601() {
    using namespace std::chrono;
    auto t = system_clock::now();
    auto tt = system_clock::to_time_t(t);
    std::tm tm;
#if defined(_WIN32) || defined(_WIN64)
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    auto ms = duration_cast<milliseconds>(t.time_since_epoch()) % 1000;
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm);
    char r[80];
    snprintf(r, sizeof(r), "%s.%03lld", buf, (long long)ms.count());
    return string(r);
}

static inline string trim(const string &s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static inline vector<string> split(const string &s, char delim) {
    vector<string> parts;
    string cur;
    stringstream ss(s);
    while (getline(ss, cur, delim)) parts.push_back(cur);
    return parts;
}

static inline string escape_json(const string &s) {
    string out;
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", (int)c);
                    out += buf;
                } else out += c;
        }
    }
    return out;
}

static inline string unescape_json(const string &s) {
    string out;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            switch (n) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    if (i + 4 < s.size()) {
                        string hex = s.substr(i+1, 4);
                        int code = stoi(hex, nullptr, 16);
                        out += (char)code; // naive handling
                        i += 4;
                    }
                } break;
                default: out += n;
            }
        } else out += c;
    }
    return out;
}

static inline long long parse_timestamp_iso(const string &iso) {
    // very simple parsing: assume format YYYY-MM-DDTHH:MM:SS(.mmm)
    std::tm tm{};
    int year=0, month=0, day=0, hour=0, min=0, sec=0;
    char t;
    double frac = 0;
    if (sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &min, &sec) >= 6) {
        tm.tm_year = year - 1900;
        tm.tm_mon = month - 1;
        tm.tm_mday = day;
        tm.tm_hour = hour;
        tm.tm_min = min;
        tm.tm_sec = sec;
#if defined(_WIN32) || defined(_WIN64)
        time_t tt = _mkgmtime(&tm); // treat as UTC; fallback may vary
#else
        time_t tt = timegm(&tm);
#endif
        return (long long)tt;
    }
    return 0;
}

// ---------------------- Data Models ----------------------
using TaskId = long long;
using BoardId = long long;

struct Task {
    TaskId id = 0;
    string title;
    string description;
    vector<string> tags;
    string created_at;
    string updated_at;
    string due_date; // ISO string, optional empty
    int priority = 0; // 0-low,1-medium,2-high
    bool done = false;
    BoardId board = 0; // which column/board
    Task() {}
    string to_json() const {
        stringstream ss;
        ss << "{";
        ss << "\"id\":" << id << ",";
        ss << "\"title\":\"" << escape_json(title) << "\",";
        ss << "\"description\":\"" << escape_json(description) << "\",";
        ss << "\"tags\":[";
        for (size_t i=0;i<tags.size();++i){
            if (i) ss<<",";
            ss << "\"" << escape_json(tags[i]) << "\"";
        }
        ss << "],";
        ss << "\"created_at\":\"" << created_at << "\",";
        ss << "\"updated_at\":\"" << updated_at << "\",";
        ss << "\"due_date\":\"" << due_date << "\",";
        ss << "\"priority\":" << priority << ",";
        ss << "\"done\":" << (done ? "true":"false") << ",";
        ss << "\"board\":" << board;
        ss << "}";
        return ss.str();
    }
    static Task from_map(const unordered_map<string,string>& m, const vector<string>& arr_tags) {
        Task t;
        if (m.count("id")) t.id = stoll(m.at("id"));
        if (m.count("title")) t.title = unescape_json(m.at("title"));
        if (m.count("description")) t.description = unescape_json(m.at("description"));
        t.tags = arr_tags;
        if (m.count("created_at")) t.created_at = m.at("created_at");
        if (m.count("updated_at")) t.updated_at = m.at("updated_at");
        if (m.count("due_date")) t.due_date = m.at("due_date");
        if (m.count("priority")) t.priority = stoi(m.at("priority"));
        if (m.count("done")) t.done = (m.at("done")=="true");
        if (m.count("board")) t.board = stoll(m.at("board"));
        return t;
    }
};

struct Board {
    BoardId id = 0;
    string name;
    string color;
    Board() {}
    string to_json() const {
        stringstream ss;
        ss << "{";
        ss << "\"id\":" << id << ",";
        ss << "\"name\":\"" << escape_json(name) << "\",";
        ss << "\"color\":\"" << escape_json(color) << "\"";
        ss << "}";
        return ss.str();
    }
    static Board from_map(const unordered_map<string,string>& m) {
        Board b;
        if (m.count("id")) b.id = stoll(m.at("id"));
        if (m.count("name")) b.name = unescape_json(m.at("name"));
        if (m.count("color")) b.color = m.at("color");
        return b;
    }
};

// ---------------------- Storage ----------------------
struct Storage {
    string filepath;
    vector<Board> boards;
    vector<Task> tasks;
    long long next_task_id = 1;
    long long next_board_id = 1;

    Storage(const string& path = "kanban_data.json") : filepath(path) {}

    bool load() {
        if (!fs::exists(filepath)) return false;
        ifstream in(filepath);
        if (!in) return false;
        string content((istreambuf_iterator<char>(in)), istreambuf_iterator<char>());
        in.close();
        // very naive JSON-ish parser just for our format
        // We'll parse arrays of boards and tasks by simple string scanning.
        // Expect top-level: {"boards":[...],"tasks":[...],"next_task_id":N,"next_board_id":M}
        auto find_section = [&](const string &key)->pair<int,int>{
            string pat = "\"" + key + "\"";
            auto pos = content.find(pat);
            if (pos==string::npos) return {-1,-1};
            auto colon = content.find(':', pos+pat.size());
            if (colon==string::npos) return {-1,-1};
            // find starting '[' or digit
            size_t s = content.find_first_not_of(" \t\r\n", colon+1);
            if (s==string::npos) return {-1,-1};
            if (content[s] == '[') {
                // find matching ]
                int depth=0;
                for (size_t i=s;i<content.size();++i) {
                    if (content[i]=='[') depth++;
                    else if (content[i]==']') {
                        depth--;
                        if (depth==0) return {(int)s,(int)i};
                    }
                }
            } else {
                // find end of token (comma or })
                size_t e = content.find_first_of(",}", s);
                if (e==string::npos) e = content.size()-1;
                return {(int)s, (int)e};
            }
            return {-1,-1};
        };

        // parse boards
        boards.clear();
        auto bsec = find_section("boards");
        if (bsec.first != -1) {
            string arr = content.substr(bsec.first, bsec.second - bsec.first + 1);
            // split objects
            size_t i=0;
            while (i < arr.size()) {
                if (arr[i] == '{') {
                    int depth=1;
                    size_t j=i+1;
                    for (; j<arr.size(); ++j) {
                        if (arr[j]=='{') depth++;
                        else if (arr[j]=='}') {
                            depth--;
                            if (depth==0) break;
                        }
                    }
                    string obj = arr.substr(i+1, j-i-1);
                    unordered_map<string,string> m;
                    // parse simple "k":value pairs
                    size_t p=0;
                    while (p < obj.size()) {
                        auto q = obj.find('"', p);
                        if (q==string::npos) break;
                        auto r = obj.find('"', q+1);
                        if (r==string::npos) break;
                        string key = obj.substr(q+1, r-q-1);
                        auto colon = obj.find(':', r+1);
                        if (colon==string::npos) break;
                        size_t vstart = obj.find_first_not_of(" \t\r\n", colon+1);
                        if (vstart==string::npos) break;
                        if (obj[vstart] == '"') {
                            auto vs = obj.find('"', vstart+1);
                            while (vs!=string::npos && obj[vs-1]=='\\') // naive escape handling
                                vs = obj.find('"', vs+1);
                            string val = obj.substr(vstart+1, vs-vstart-1);
                            m[key] = val;
                            p = vs+1;
                        } else {
                            // number or bareword
                            size_t vend = obj.find_first_of(",}", vstart);
                            if (vend==string::npos) vend = obj.size();
                            string val = obj.substr(vstart, vend-vstart);
                            m[key] = trim(val);
                            p = vend+1;
                        }
                    }
                    boards.push_back(Board::from_map(m));
                    i = j+1;
                } else i++;
            }
        }
        // parse tasks
        tasks.clear();
        auto tsec = find_section("tasks");
        if (tsec.first != -1) {
            string arr = content.substr(tsec.first, tsec.second - tsec.first + 1);
            size_t i=0;
            while (i < arr.size()) {
                if (arr[i] == '{') {
                    int depth=1;
                    size_t j=i+1;
                    for (; j<arr.size(); ++j) {
                        if (arr[j]=='{') depth++;
                        else if (arr[j]=='}') {
                            depth--;
                            if (depth==0) break;
                        }
                    }
                    string obj = arr.substr(i+1, j-i-1);
                    unordered_map<string,string> m;
                    vector<string> arr_tags;
                    size_t p=0;
                    while (p < obj.size()) {
                        auto q = obj.find('"', p);
                        if (q==string::npos) break;
                        auto r = obj.find('"', q+1);
                        if (r==string::npos) break;
                        string key = obj.substr(q+1, r-q-1);
                        auto colon = obj.find(':', r+1);
                        if (colon==string::npos) break;
                        size_t vstart = obj.find_first_not_of(" \t\r\n", colon+1);
                        if (vstart==string::npos) break;
                        if (obj[vstart] == '"') {
                            auto vs = obj.find('"', vstart+1);
                            while (vs!=string::npos && obj[vs-1]=='\\') vs = obj.find('"', vs+1);
                            string val = obj.substr(vstart+1, vs-vstart-1);
                            m[key] = val;
                            p = vs+1;
                        } else if (obj[vstart]=='[') {
                            // parse array (only tags expected)
                            size_t aend = obj.find(']', vstart+1);
                            if (aend==string::npos) aend = obj.size()-1;
                            string sub = obj.substr(vstart+1, aend-vstart-1);
                            size_t sp=0;
                            while (sp < sub.size()) {
                                auto s1 = sub.find('"', sp);
                                if (s1==string::npos) break;
                                auto s2 = sub.find('"', s1+1);
                                if (s2==string::npos) break;
                                string val = sub.substr(s1+1, s2-s1-1);
                                arr_tags.push_back(val);
                                sp = s2+1;
                                auto comma = sub.find(',', sp);
                                if (comma==string::npos) break;
                                sp = comma+1;
                            }
                            p = aend+1;
                        } else {
                            // number or bareword
                            size_t vend = obj.find_first_of(",}", vstart);
                            if (vend==string::npos) vend = obj.size();
                            string val = obj.substr(vstart, vend-vstart);
                            m[key] = trim(val);
                            p = vend+1;
                        }
                    }
                    tasks.push_back(Task::from_map(m, arr_tags));
                    i = j+1;
                } else i++;
            }
        }
        // parse next ids
        auto nt = find_section("next_task_id");
        if (nt.first != -1) {
            string token = content.substr(nt.first, nt.second - nt.first + 1);
            next_task_id = stoll(trim(token));
        }
        auto nb = find_section("next_board_id");
        if (nb.first != -1) {
            string token = content.substr(nb.first, nb.second - nb.first + 1);
            next_board_id = stoll(trim(token));
        }

        return true;
    }

    bool save() {
        ofstream out(filepath + ".tmp");
        if (!out) return false;
        out << "{\n";
        out << "\"boards\": [\n";
        for (size_t i=0;i<boards.size();++i){
            out << boards[i].to_json();
            if (i+1<boards.size()) out << ",";
            out << "\n";
        }
        out << "],\n";
        out << "\"tasks\": [\n";
        for (size_t i=0;i<tasks.size();++i){
            out << tasks[i].to_json();
            if (i+1<tasks.size()) out << ",";
            out << "\n";
        }
        out << "],\n";
        out << "\"next_task_id\": " << next_task_id << ",\n";
        out << "\"next_board_id\": " << next_board_id << "\n";
        out << "}\n";
        out.close();
        fs::rename(filepath + ".tmp", filepath);
        return true;
    }

    Board create_board(const string& name, const string& color="#ffffff") {
        Board b;
        b.id = next_board_id++;
        b.name = name;
        b.color = color;
        boards.push_back(b);
        return b;
    }

    Task create_task(const string& title, const string& description, BoardId bid, const vector<string>& tags = {}) {
        Task t;
        t.id = next_task_id++;
        t.title = title;
        t.description = description;
        t.tags = tags;
        t.created_at = now_iso8601();
        t.updated_at = t.created_at;
        t.board = bid;
        tasks.push_back(t);
        return t;
    }

    bool remove_task(TaskId id) {
        auto it = std::find_if(tasks.begin(), tasks.end(), [&](const Task& t){return t.id==id;});
        if (it==tasks.end()) return false;
        tasks.erase(it);
        return true;
    }

    bool update_task(const Task& newtask) {
        for (auto &t : tasks) {
            if (t.id == newtask.id) {
                t = newtask;
                t.updated_at = now_iso8601();
                return true;
            }
        }
        return false;
    }

    Board* find_board(BoardId id) {
        for (auto &b : boards) if (b.id == id) return &b;
        return nullptr;
    }

    Task* find_task(TaskId id) {
        for (auto &t : tasks) if (t.id == id) return &t;
        return nullptr;
    }
};

// ---------------------- Undo/Redo System ----------------------
struct Command {
    virtual ~Command() {}
    virtual void execute(Storage& s) = 0;
    virtual void undo(Storage& s) = 0;
    virtual string name() const = 0;
};

struct CmdCreateTask : public Command {
    Task task;
    CmdCreateTask(const Task& t): task(t) {}
    void execute(Storage& s) override {
        // ensure id uniqueness
        if (s.find_task(task.id) == nullptr) {
            s.tasks.push_back(task);
        }
    }
    void undo(Storage& s) override {
        s.remove_task(task.id);
    }
    string name() const override { return "CreateTask"; }
};

struct CmdRemoveTask : public Command {
    Task task;
    CmdRemoveTask(const Task& t): task(t) {}
    void execute(Storage& s) override {
        s.remove_task(task.id);
    }
    void undo(Storage& s) override {
        s.tasks.push_back(task);
    }
    string name() const override { return "RemoveTask"; }
};

struct CmdUpdateTask : public Command {
    Task oldt, newt;
    CmdUpdateTask(const Task& o, const Task& n): oldt(o), newt(n) {}
    void execute(Storage& s) override {
        s.update_task(newt);
    }
    void undo(Storage& s) override {
        s.update_task(oldt);
    }
    string name() const override { return "UpdateTask"; }
};

// ---------------------- CLI ----------------------
struct CLI {
    Storage storage;
    vector<unique_ptr<Command>> history;
    int hist_pos = 0; // points to end (for redo)
    atomic<bool> running { true };
    thread reminder_thread;
    atomic<bool> rem_running { false };

    CLI(const string& path="kanban_data.json"): storage(path) {
        storage.load();
        if (storage.boards.empty()) {
            // create default columns
            storage.create_board("Backlog", "#f0f0f0");
            storage.create_board("To Do", "#e6f7ff");
            storage.create_board("In Progress", "#fff7e6");
            storage.create_board("Done", "#e6ffe6");
            storage.save();
        }
        // start reminder thread
        rem_running = true;
        reminder_thread = thread([this](){ reminder_loop(); });
    }

    ~CLI() {
        rem_running = false;
        if (reminder_thread.joinable()) reminder_thread.join();
    }

    void reminder_loop() {
        while (rem_running) {
            check_due_soon();
            for (int i=0;i<5 && rem_running;i++) this_thread::sleep_for(chrono::seconds(1));
        }
    }

    void check_due_soon() {
        auto now = chrono::system_clock::now();
        for (auto &t : storage.tasks) {
            if (!t.due_date.empty() && !t.done) {
                // very rough parse
                long long ts = parse_timestamp_iso(t.due_date);
                if (ts == 0) continue;
                time_t tt = (time_t)ts;
                auto due_time = chrono::system_clock::from_time_t(tt);
                auto diff = due_time - now;
                if (diff <= chrono::hours(24) && diff > chrono::hours(0)) {
                    // print a reminder
                    cout << "\n=== REMINDER === Task '" << t.title << "' is due within 24 hours (due " << t.due_date << ")\n";
                } else if (diff <= chrono::hours(0) && diff > chrono::hours(-24)) {
                    cout << "\n=== ALERT === Task '" << t.title << "' is overdue (due " << t.due_date << ")\n";
                }
            }
        }
    }

    void push_command(unique_ptr<Command> cmd) {
        // when new command executed, drop any redo history beyond hist_pos
        if (hist_pos < (int)history.size()) {
            history.erase(history.begin() + hist_pos, history.end());
        }
        cmd->execute(storage);
        history.push_back(move(cmd));
        hist_pos = history.size();
        storage.save();
    }

    bool undo() {
        if (hist_pos == 0) return false;
        hist_pos--;
        history[hist_pos]->undo(storage);
        storage.save();
        return true;
    }

    bool redo() {
        if (hist_pos >= (int)history.size()) return false;
        history[hist_pos]->execute(storage);
        hist_pos++;
        storage.save();
        return true;
    }

    void repl() {
        cout << "Welcome to Kanban CLI — type 'help' for commands.\n";
        string line;
        while (running) {
            cout << "\n> ";
            if (!std::getline(cin, line)) break;
            line = trim(line);
            if (line.empty()) continue;
            handle_command(line);
        }
        cout << "Goodbye.\n";
    }

    void handle_command(const string& raw) {
        auto parts = split(raw, ' ');
        string cmd = parts[0];
        if (cmd == "help") {
            print_help();
        } else if (cmd == "exit" || cmd == "quit") {
            running = false;
            rem_running = false;
        } else if (cmd == "boards") {
            list_boards();
        } else if (cmd == "add-board") {
            // rest is name
            string rest = raw.substr(strlen("add-board"));
            rest = trim(rest);
            if (rest.empty()) {
                cout << "Usage: add-board <name>\n";
            } else {
                Board b = storage.create_board(rest);
                storage.save();
                cout << "Created board '" << b.name << "' id=" << b.id << "\n";
            }
        } else if (cmd == "add-task") {
            // interactive creation if no args
            string rest = raw.substr(strlen("add-task"));
            rest = trim(rest);
            if (rest.empty()) {
                interactive_add_task();
            } else {
                // parse: title | desc | boardid | tags(comma)
                auto segments = split(rest, '|');
                string title = trim(segments.size()>0?segments[0]:"");
                string desc = segments.size()>1?trim(segments[1]):"";
                BoardId bid = segments.size()>2?stoll(trim(segments[2])):storage.boards.front().id;
                vector<string> tags;
                if (segments.size()>3) {
                    auto tks = split(trim(segments[3]), ',');
                    for (auto &tk : tks) if (!trim(tk).empty()) tags.push_back(trim(tk));
                }
                Task t = storage.create_task(title, desc, bid, tags);
                storage.save();
                cout << "Created task id=" << t.id << " title='" << t.title << "'\n";
                // record history
                push_command(make_unique<CmdCreateTask>(t));
            }
        } else if (cmd == "list") {
            // list [board id or all] [--sort=priority|due]
            string rest = raw.substr(strlen("list"));
            rest = trim(rest);
            if (rest.empty()) list_all_tasks();
            else {
                if (all_of(rest.begin(), rest.end(), ::isdigit)) {
                    BoardId bid = stoll(rest);
                    list_tasks_in_board(bid);
                } else {
                    list_all_tasks(); // fallback
                }
            }
        } else if (cmd == "show") {
            // show <taskid>
            if (parts.size() < 2) cout << "Usage: show <taskid>\n";
            else {
                TaskId id = stoll(parts[1]);
                show_task(id);
            }
        } else if (cmd == "move") {
            // move <taskid> <boardid>
            if (parts.size() < 3) cout << "Usage: move <taskid> <boardid>\n";
            else {
                TaskId id = stoll(parts[1]);
                BoardId bid = stoll(parts[2]);
                move_task(id, bid);
            }
        } else if (cmd == "done") {
            // done <taskid>
            if (parts.size() < 2) cout << "Usage: done <taskid>\n";
            else {
                TaskId id = stoll(parts[1]);
                mark_done(id, true);
            }
        } else if (cmd == "undone") {
            if (parts.size() < 2) cout << "Usage: undone <taskid>\n";
            else {
                TaskId id = stoll(parts[1]);
                mark_done(id, false);
            }
        } else if (cmd == "delete") {
            if (parts.size() < 2) cout << "Usage: delete <taskid>\n";
            else {
                TaskId id = stoll(parts[1]);
                delete_task(id);
            }
        } else if (cmd == "edit") {
            // edit <taskid> field=value ...
            if (parts.size() < 2) cout << "Usage: edit <taskid>\n";
            else {
                TaskId id = stoll(parts[1]);
                interactive_edit_task(id);
            }
        } else if (cmd == "search") {
            // search <query>
            string q = raw.substr(strlen("search"));
            q = trim(q);
            if (q.empty()) cout << "Usage: search <query>\n";
            else search_tasks(q);
        } else if (cmd == "undo") {
            if (!undo()) cout << "Nothing to undo.\n";
            else cout << "Undone.\n";
        } else if (cmd == "redo") {
            if (!redo()) cout << "Nothing to redo.\n";
            else cout << "Redone.\n";
        } else if (cmd == "export") {
            string fn = "kanban_export.csv";
            if (parts.size() > 1) fn = parts[1];
            export_csv(fn);
        } else if (cmd == "import") {
            if (parts.size() < 2) cout << "Usage: import <csvfile>\n";
            else import_csv(parts[1]);
        } else if (cmd == "save") {
            storage.save();
            cout << "Saved.\n";
        } else if (cmd == "help-commands") {
            cout << "Extra commands: export, import\n";
        } else {
            cout << "Unknown command. Type 'help' for commands.\n";
        }
    }

    void print_help() {
        cout <<
        "Commands:\n"
        "  help                 Show this help\n"
        "  boards               List boards (columns)\n"
        "  add-board <name>     Create a new board/column\n"
        "  add-task             Add a task interactively\n"
        "  add-task title|desc|boardid|tag1,tag2  Add task quickly\n"
        "  list                 List all tasks\n"
        "  list <boardid>       List tasks in a board\n"
        "  show <taskid>        Show task details\n"
        "  move <taskid> <boardid> Move task to board\n"
        "  done <taskid>        Mark task done\n"
        "  undone <taskid>      Mark task not done\n"
        "  delete <taskid>      Delete task\n"
        "  edit <taskid>        Edit a task interactively\n"
        "  search <query>       Search tasks by title/desc/tags\n"
        "  undo / redo          Undo or redo last action\n"
        "  export <file>        Export tasks to CSV (default kanban_export.csv)\n"
        "  import <file>        Import tasks from CSV (title,desc,boardid,tags,due,priority)\n"
        "  save                 Save to disk\n"
        "  exit                 Exit program\n";
    }

    void list_boards() {
        cout << "Boards:\n";
        for (auto &b : storage.boards) {
            cout << "  id=" << b.id << " : " << b.name << " (" << b.color << ")\n";
        }
    }

    void list_all_tasks() {
        cout << "All tasks:\n";
        for (auto &b : storage.boards) {
            cout << "\n[" << b.id << "] " << b.name << ":\n";
            for (auto &t : storage.tasks) {
                if (t.board == b.id) {
                    print_task_brief(t);
                }
            }
        }
    }

    void list_tasks_in_board(BoardId bid) {
        Board* b = storage.find_board(bid);
        if (!b) {
            cout << "Board not found.\n";
            return;
        }
        cout << "Tasks in " << b->name << ":\n";
        for (auto &t : storage.tasks) if (t.board == bid) print_task_brief(t);
    }

    void print_task_brief(const Task& t) {
        cout << "  (" << t.id << ") ";
        if (t.done) cout << "[x] ";
        else cout << "[ ] ";
        cout << t.title;
        if (!t.tags.empty()) {
            cout << " {";
            for (size_t i=0;i<t.tags.size();++i) {
                if (i) cout << ",";
                cout << t.tags[i];
            }
            cout << "}";
        }
        if (!t.due_date.empty()) cout << " due:" << t.due_date;
        cout << "\n";
    }

    void show_task(TaskId id) {
        Task* t = storage.find_task(id);
        if (!t) { cout << "Task not found.\n"; return; }
        cout << "Task " << t->id << " — " << t->title << "\n";
        cout << "Description: " << t->description << "\n";
        cout << "Tags: ";
        for (size_t i=0;i<t->tags.size();++i) {
            if (i) cout << ", ";
            cout << t->tags[i];
        }
        cout << "\n";
        cout << "Priority: " << (t->priority==2?"High":t->priority==1?"Medium":"Low") << "\n";
        cout << "Done: " << (t->done?"Yes":"No") << "\n";
        cout << "Board: " << t->board << "\n";
        cout << "Created: " << t->created_at << "\n";
        cout << "Updated: " << t->updated_at << "\n";
        if (!t->due_date.empty()) cout << "Due: " << t->due_date << "\n";
    }

    void interactive_add_task() {
        string title, desc, sboard, stamps, tagline;
        cout << "Title: "; getline(cin, title); title = trim(title);
        cout << "Description: "; getline(cin, desc); desc = trim(desc);
        list_boards();
        cout << "Board id (enter for default 1): "; getline(cin, sboard); sboard = trim(sboard);
        BoardId bid = storage.boards.front().id;
        if (!sboard.empty()) bid = stoll(sboard);
        cout << "Tags (comma-separated): "; getline(cin, tagline);
        vector<string> tags;
        for (auto &tk : split(tagline, ',')) if (!trim(tk).empty()) tags.push_back(trim(tk));
        cout << "Due date (YYYY-MM-DDTHH:MM:SS) or blank: "; getline(cin, stamps);
        string due = trim(stamps);
        cout << "Priority (0-low,1-medium,2-high) default 0: ";
        string spri; getline(cin, spri);
        int pri = 0; if (!spri.empty()) pri = stoi(spri);
        Task t = storage.create_task(title, desc, bid, tags);
        t.due_date = due;
        t.priority = pri;
        storage.update_task(t);
        storage.save();
        cout << "Task created id=" << t.id << "\n";
        push_command(make_unique<CmdCreateTask>(t));
    }

    void move_task(TaskId id, BoardId bid) {
        Task* t = storage.find_task(id);
        if (!t) { cout << "Task not found.\n"; return; }
        Task old = *t;
        t->board = bid;
        t->updated_at = now_iso8601();
        storage.save();
        cout << "Moved.\n";
        push_command(make_unique<CmdUpdateTask>(old, *t));
    }

    void mark_done(TaskId id, bool done) {
        Task* t = storage.find_task(id);
        if (!t) { cout << "Task not found.\n"; return; }
        Task old = *t;
        t->done = done;
        t->updated_at = now_iso8601();
        storage.save();
        cout << (done ? "Marked done.\n" : "Marked not done.\n");
        push_command(make_unique<CmdUpdateTask>(old, *t));
    }

    void delete_task(TaskId id) {
        Task* t = storage.find_task(id);
        if (!t) { cout << "Task not found.\n"; return; }
        Task old = *t;
        storage.remove_task(id);
        storage.save();
        cout << "Deleted.\n";
        push_command(make_unique<CmdRemoveTask>(old));
    }

    void interactive_edit_task(TaskId id) {
        Task* t = storage.find_task(id);
        if (!t) { cout << "Task not found.\n"; return; }
        Task old = *t;
        cout << "Editing task " << t->id << ". Leave blank to keep current.\n";
        cout << "Title (" << t->title << "): "; string s; getline(cin, s); if (!trim(s).empty()) t->title = trim(s);
        cout << "Description: "; getline(cin, s); if (!trim(s).empty()) t->description = trim(s);
        cout << "Tags (comma): "; getline(cin, s); if (!trim(s).empty()) { t->tags.clear(); for (auto &tk : split(s, ',')) if (!trim(tk).empty()) t->tags.push_back(trim(tk)); }
        cout << "Due date (" << t->due_date << "): "; getline(cin, s); if (!trim(s).empty()) t->due_date = trim(s);
        cout << "Priority (" << t->priority << "): "; getline(cin, s); if (!trim(s).empty()) t->priority = stoi(trim(s));
        cout << "Board (" << t->board << "): "; getline(cin, s); if (!trim(s).empty()) t->board = stoll(trim(s));
        t->updated_at = now_iso8601();
        storage.save();
        cout << "Saved.\n";
        push_command(make_unique<CmdUpdateTask>(old, *t));
    }

    void search_tasks(const string& q) {
        string qlow = q;
        transform(qlow.begin(), qlow.end(), qlow.begin(), ::tolower);
        cout << "Search results for '" << q << "':\n";
        for (auto &t : storage.tasks) {
            string hay = t.title + " " + t.description;
            for (auto &tk : t.tags) hay += " " + tk;
            string hayl = hay;
            transform(hayl.begin(), hayl.end(), hayl.begin(), ::tolower);
            if (hayl.find(qlow) != string::npos) print_task_brief(t);
        }
    }

    void export_csv(const string& file) {
        ofstream out(file);
        if (!out) { cout << "Cannot open file for writing.\n"; return; }
        out << "id,title,description,board,tags,due,priority,done,created_at,updated_at\n";
        for (auto &t : storage.tasks) {
            out << t.id << ",";
            out << "\"" << escape_json(t.title) << "\",";
            out << "\"" << escape_json(t.description) << "\",";
            out << t.board << ",";
            out << "\"";
            for (size_t i=0;i<t.tags.size();++i){ if (i) out<<","; out<<escape_json(t.tags[i]); }
            out << "\",";
            out << "\"" << t.due_date << "\",";
            out << t.priority << ",";
            out << (t.done?"1":"0") << ",";
            out << "\"" << t.created_at << "\",";
            out << "\"" << t.updated_at << "\"\n";
        }
        out.close();
        cout << "Exported to " << file << "\n";
    }

    void import_csv(const string& file) {
        ifstream in(file);
        if (!in) { cout << "Cannot open file.\n"; return; }
        string header;
        getline(in, header);
        string line;
        int imported = 0;
        while (getline(in, line)) {
            // naive CSV parse for our expected format
            vector<string> cols;
            string cur;
            bool inq = false;
            for (size_t i=0;i<line.size();++i) {
                char c = line[i];
                if (c == '"' ) {
                    if (!inq) { inq = true; }
                    else {
                        if (i+1 < line.size() && line[i+1] == '"') { cur += '"'; i++; } // escaped
                        else inq = false;
                    }
                } else if (c == ',' && !inq) {
                    cols.push_back(cur); cur.clear();
                } else cur += c;
            }
            cols.push_back(cur);
            if (cols.size() < 10) continue;
            string title = unescape_json(cols[1]);
            string desc = unescape_json(cols[2]);
            BoardId bid = stoll(cols[3]);
            vector<string> tags;
            string tagfield = unescape_json(cols[4]);
            for (auto &tk : split(tagfield, ',')) if (!trim(tk).empty()) tags.push_back(trim(tk));
            string due = unescape_json(cols[5]);
            int pri = stoi(cols[6]);
            bool done = (cols[7] == "1");
            Task t = storage.create_task(title, desc, bid, tags);
            t.due_date = due;
            t.priority = pri;
            t.done = done;
            storage.update_task(t);
            imported++;
        }
        storage.save();
        cout << "Imported " << imported << " tasks.\n";
    }
};

// ---------------------- Main ----------------------
int main(int argc, char** argv) {
    ios::sync_with_stdio(false);
    cin.tie(nullptr);

    string path = "kanban_data.json";
    if (argc > 1) path = argv[1];
    try {
        CLI cli(path);
        cli.repl();
    } catch (const exception &ex) {
        cerr << "Fatal error: " << ex.what() << "\n";
        return 1;
    }
    return 
