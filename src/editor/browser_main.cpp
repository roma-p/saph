// MillSaph's preset window (millsaph_preset_browser): the presets of one effect as
// thumbnails, to pick one. Every effect's Load Preset button runs it and waits:
//   millsaph_preset_browser --dir <the effect's presets folder> --out picked.txt [--title T]
// Exit code 0: a preset picked (the path of its file in --out), 1: cancelled.
// --screenshot file.ppm draws the window once into a file and exits (tests); --select name
// selects that preset first.
// A preset: <name>.json ({"name", "tags", "params"}, common/preset.h) and its thumbnail
// <name>.png beside it.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>
#include <nlohmann/json.hpp>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "window.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

namespace fs = std::filesystem;

namespace {

struct Preset {
    std::string name, path, thumbnail, lower; // lower: name and tags in lower case (search)
    std::vector<std::string> tags;
    GLuint texture = 0;
    int w = 0, h = 0;
    bool tried = false; // thumbnail read (or missing)
};

struct App {
    std::vector<Preset> presets;
    std::vector<std::string> tags; // every tag, sorted
    int tag = 0;                    // 0: all, else tags[tag - 1]
    char search[128] = "";
    float tile = 150.0f;            // thumbnail width
    int selected = -1;
    std::string out_path, title;
    bool picked = false, quit = false;
};

std::string lower(std::string s) {
    for (char &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}

// A preset file's name and tags, read without the rest (its settings: a lens text can be a
// third of a megabyte, read for every preset each time the window opens): the members before
// "params", the file's first object only.
struct Head : nlohmann::json::json_sax_t {
    std::string member, name;
    std::vector<std::string> tags;
    bool is_preset = false;
    int depth = 0;
    bool null() override { return true; }
    bool boolean(bool) override { return true; }
    bool number_integer(number_integer_t) override { return true; }
    bool number_unsigned(number_unsigned_t) override { return true; }
    bool number_float(number_float_t, const string_t &) override { return true; }
    bool string(string_t &v) override {
        if (depth == 1 && member == "name")
            name = v;
        else if (depth == 2 && member == "tags")
            tags.push_back(v);
        return true;
    }
    bool binary(binary_t &) override { return true; }
    bool start_object(std::size_t) override { return ++depth > 0; }
    bool key(string_t &k) override {
        if (depth == 1)
            member = k;
        if (depth == 1 && k == "params")
            is_preset = true;
        return !(depth == 1 && k == "params"); // (the settings: not read)
    }
    bool end_object() override { return --depth >= 0; }
    bool start_array(std::size_t) override { return ++depth > 0; }
    bool end_array() override { return --depth >= 0; }
    bool parse_error(std::size_t, const std::string &, const nlohmann::detail::exception &) override {
        return false;
    }
};

// The presets of `dir`: "Default" first, then by name (case aside).
void load(App &app, const std::string &dir) {
    std::error_code ec;
    std::set<std::string> tags;
    for (const auto &entry : fs::directory_iterator(dir, ec)) {
        if (entry.path().extension() != ".json")
            continue;
        // (the file's start, its whole only when the start does not reach "params")
        Head head;
        std::ifstream f(entry.path(), std::ios::binary);
        std::string start(65536, '\0');
        f.read(&start[0], (std::streamsize)start.size());
        start.resize((size_t)f.gcount());
        nlohmann::json::sax_parse(start, &head);
        if (!head.is_preset) {
            head = Head();
            nlohmann::json::sax_parse(window::read_file(entry.path().string()), &head);
        }
        if (!head.is_preset)
            continue;
        Preset p;
        p.path = entry.path().string();
        p.thumbnail = fs::path(entry.path()).replace_extension(".png").string();
        p.name = head.name.empty() ? entry.path().stem().string() : head.name;
        p.lower = lower(p.name);
        for (const auto &t : head.tags) {
            p.tags.push_back(t);
            tags.insert(t);
            p.lower += " " + lower(t);
        }
        app.presets.push_back(std::move(p));
    }
    std::sort(app.presets.begin(), app.presets.end(), [](const Preset &a, const Preset &b) {
        const bool da = a.name == "Default", db = b.name == "Default";
        return da != db ? da : lower(a.name) < lower(b.name);
    });
    app.tags.assign(tags.begin(), tags.end());
}

// Reads a preset's thumbnail into a texture (once).
void thumbnail(Preset &p) {
    p.tried = true;
    int n = 0;
    unsigned char *px = stbi_load(p.thumbnail.c_str(), &p.w, &p.h, &n, 4);
    if (!px)
        return;
    glGenTextures(1, &p.texture);
    glBindTexture(GL_TEXTURE_2D, p.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, p.w, p.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    stbi_image_free(px);
}

bool visible(const App &app, const Preset &p) {
    if (app.tag > 0 && std::find(p.tags.begin(), p.tags.end(), app.tags[app.tag - 1]) == p.tags.end())
        return false;
    return !app.search[0] || p.lower.find(lower(app.search)) != std::string::npos;
}

void pick(App &app) {
    if (app.selected < 0)
        return;
    std::ofstream f(app.out_path, std::ios::binary);
    f << app.presets[app.selected].path << "\n";
    app.picked = (bool)f;
    app.quit = true;
}

// A thumbnail (or a dark box until it is read) of w pixels, 16:9.
void image(Preset &p, float w) {
    const float h = w * 9.0f / 16.0f;
    if (p.texture) {
        ImGui::Image((ImTextureID)(intptr_t)p.texture, ImVec2(w, h));
    } else {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + w, at.y + h),
                                                  IM_COL32(20, 20, 20, 255), 4.0f);
        ImGui::Dummy(ImVec2(w, h));
    }
}

void frame(App &app) {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("presets", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    const float right = 380.0f;

    // the list: search, tag, size, then the thumbnails
    ImGui::BeginChild("list", ImVec2(ImGui::GetContentRegionAvail().x - right, 0));
    ImGui::SetNextItemWidth(260);
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##search", "Search presets", app.search, sizeof app.search);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180);
    if (ImGui::BeginCombo("##tag", app.tag ? app.tags[app.tag - 1].c_str() : "All tags")) {
        if (ImGui::Selectable("All tags", app.tag == 0))
            app.tag = 0;
        for (int i = 0; i < (int)app.tags.size(); ++i)
            if (ImGui::Selectable(app.tags[i].c_str(), app.tag == i + 1))
                app.tag = i + 1;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140);
    ImGui::SliderFloat("##size", &app.tile, 90.0f, 320.0f, "Size %.0f");
    int shown = 0;
    for (const Preset &p : app.presets)
        shown += visible(app, p);
    ImGui::SameLine();
    ImGui::TextDisabled("%d presets", shown);

    ImGui::BeginChild("grid", ImVec2(0, 0), ImGuiChildFlags_Borders);
    const float pad = 10.0f, cell = app.tile + pad;
    const int columns = std::max(1, (int)((ImGui::GetContentRegionAvail().x + pad) / cell));
    int col = 0, reads = 0;
    for (int i = 0; i < (int)app.presets.size(); ++i) {
        Preset &p = app.presets[i];
        if (!visible(app, p))
            continue;
        if (col > 0)
            ImGui::SameLine(0.0f, pad);
        ImGui::BeginGroup();
        ImGui::PushID(i);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        // a few thumbnails read per frame, those on screen first (the window opens at once)
        if (!p.tried && reads < 6 && ImGui::IsRectVisible(ImVec2(app.tile, app.tile)))
            ++reads, thumbnail(p);
        image(p, app.tile);
        // the name, cut to the tile
        std::string label = p.name;
        while (label.size() > 3 && ImGui::CalcTextSize(label.c_str()).x > app.tile)
            label = label.substr(0, label.size() - 4) + "...";
        ImGui::TextUnformatted(label.c_str());
        const ImVec2 end(at.x + app.tile, ImGui::GetCursorScreenPos().y);
        ImGui::SetCursorScreenPos(at);
        if (ImGui::InvisibleButton("tile", ImVec2(app.tile, end.y - at.y)))
            app.selected = i;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            app.selected = i;
            pick(app);
        }
        if (app.selected == i || ImGui::IsItemHovered())
            ImGui::GetWindowDrawList()->AddRect(
                ImVec2(at.x - 3, at.y - 3), ImVec2(end.x + 3, end.y + 1),
                app.selected == i ? IM_COL32(40, 120, 220, 255) : IM_COL32(120, 120, 120, 255),
                5.0f, 0, app.selected == i ? 3.0f : 1.0f);
        ImGui::PopID();
        ImGui::EndGroup();
        if (++col == columns)
            col = 0;
        else
            continue;
        ImGui::Dummy(ImVec2(0, pad * 0.5f));
    }
    for (Preset &p : app.presets) // then the others, a few per frame
        if (!p.tried && reads < 2)
            ++reads, thumbnail(p);
    ImGui::EndChild();
    ImGui::EndChild();

    // the selected preset
    ImGui::SameLine();
    ImGui::BeginChild("info", ImVec2(0, 0), ImGuiChildFlags_Borders);
    ImGui::TextDisabled("%s", app.title.c_str());
    ImGui::Separator();
    if (app.selected >= 0) {
        Preset &p = app.presets[app.selected];
        if (!p.tried)
            thumbnail(p);
        image(p, ImGui::GetContentRegionAvail().x);
        ImGui::Spacing();
        ImGui::TextWrapped("%s", p.name.c_str());
        if (!p.tags.empty()) {
            ImGui::Spacing();
            ImGui::TextDisabled("Tags");
            for (size_t t = 0; t < p.tags.size(); ++t) {
                if (t)
                    ImGui::SameLine();
                ImGui::SmallButton(p.tags[t].c_str());
            }
        }
    } else {
        ImGui::TextDisabled("Pick a preset.");
    }
    const float buttons = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - buttons - ImGui::GetStyle().WindowPadding.y);
    ImGui::BeginDisabled(app.selected < 0);
    if (ImGui::Button("Load", ImVec2(120, 0)))
        pick(app);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0)))
        app.quit = true;
    ImGui::EndChild();
    ImGui::End();

    if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        app.quit = true;
    if ((ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) &&
        app.selected >= 0)
        pick(app);
}

} // namespace

int main(int argc, char **argv) {
    App app;
    std::string dir, select;
    const char *shot = nullptr;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--dir"))
            dir = argv[i + 1];
        else if (!std::strcmp(argv[i], "--out"))
            app.out_path = argv[i + 1];
        else if (!std::strcmp(argv[i], "--title"))
            app.title = argv[i + 1];
        else if (!std::strcmp(argv[i], "--screenshot"))
            shot = argv[i + 1];
        else if (!std::strcmp(argv[i], "--select"))
            select = argv[i + 1];
    }
    load(app, dir);
    if (app.presets.empty()) {
        std::fprintf(stderr, "millsaph_preset_browser: no presets in %s\n", dir.c_str());
        return 2;
    }
    for (int i = 0; i < (int)app.presets.size(); ++i)
        if (app.presets[i].name == select)
            app.selected = i;
    if (app.selected < 0)
        app.selected = 0;

    const std::string title = "MillSaph Presets" + (app.title.empty() ? "" : " - " + app.title);
    window::Loop loop;
    loop.frame = [&] { frame(app); };
    loop.wait = [&] {
        bool pending = false; // (thumbnails still to read: keep drawing)
        for (const Preset &p : app.presets)
            pending |= !p.tried;
        return pending ? -1.0 : 0.5;
    };
    loop.quit = [&] { return app.quit; };
    loop.shut_down = [&] {
        for (Preset &p : app.presets)
            if (p.texture)
                glDeleteTextures(1, &p.texture);
    };
    if (window::run(title.c_str(), 1280, 780, shot, 60, loop) != 0)
        return 2;
    return app.picked ? 0 : 1;
}
