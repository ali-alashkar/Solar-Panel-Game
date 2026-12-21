#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>
#include <conio.h>
#include <windows.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

#define GRID_WIDTH 72
#define GRID_HEIGHT 40
#define TOTAL_ZONES 9
#define ZONE_WIDTH 9
#define ZONE_HEIGHT 7
#define MAX_PANELS 100
#define MAX_CLOUDS 11

#define WATTS_CLEAN 12
#define WATTS_DUSTY 10
#define WATTS_HEAVY 7
#define WATTS_VERY_DUSTY 3
#define FULL_PANEL_WATTS 12

#define SIM_TICK_MS 250
#define TICK_DURATION_SEC 0.25
#define SCREEN_REFRESH_MS 80
#define KEY_POLL_MS 8

#define DUST_BUILDUP_CHANCE 8
#define NORMAL_FAIL_RATE 1
#define DUSTY_FAIL_RATE 5

#define REQUIRED_SUPPLY_PCT 70
#define LOW_POWER_TIMEOUT_MS 20000

#define MIN_CLOUD_LEVEL 1
#define MAX_CLOUD_LEVEL 5
#define START_CLOUD_LEVEL 2

#define MIN_CONSOLE_COLS 120
#define MIN_CONSOLE_ROWS 43

#define CELL_EMPTY 0
#define CELL_ZONE 1
#define CELL_PANEL 2

#define STOP_NONE 0
#define STOP_LOW_POWER 1
#define STOP_BY_USER 2

typedef struct {
    int x;
    int y;
    int width;
    int height;
    char type;
    char id[4];
    int demand;
    int supplied;
} Zone;

typedef struct {
    int placed;
    int x;
    int y;
    int dust;
    int failed;
    long ticks_alive;
    int under_cloud;
    int output;
    int connected;
} Panel;

typedef struct {
    int x;
    int y;
    int width;
    int height;
} Cloud;

typedef struct {
    int count;
    int min_width;
    int max_width;
    int min_height;
    int max_height;
} CloudSetting;

typedef struct {
    char symbol[8];
    int fg_color;
    int has_cloud_bg;
    int selected;
} GridCell;

const char *BOX_STYLES[3][6] = {
    { "\xE2\x94\x8C", "\xE2\x94\x90", "\xE2\x94\x94", "\xE2\x94\x98", "\xE2\x94\x80", "\xE2\x94\x82" },
    { "\xE2\x95\x94", "\xE2\x95\x97", "\xE2\x95\x9A", "\xE2\x95\x9D", "\xE2\x95\x90", "\xE2\x95\x91" },
    { "\xE2\x94\x8F", "\xE2\x94\x93", "\xE2\x94\x97", "\xE2\x94\x9B", "\xE2\x94\x81", "\xE2\x94\x83" }
};

const CloudSetting CLOUD_SETTINGS[MAX_CLOUD_LEVEL] = {
    { 7,  8, 14, 2,  4 },
    { 8, 10, 18, 3,  6 },
    { 9, 12, 22, 4,  8 },
    { 10, 14, 26, 5, 10 },
    { 11, 16, 30, 6, 12 }
};

int cell_type[GRID_HEIGHT][GRID_WIDTH];
int cell_zone_id[GRID_HEIGHT][GRID_WIDTH];
int cell_panel_id[GRID_HEIGHT][GRID_WIDTH];

Zone zones[TOTAL_ZONES];
Panel panels[MAX_PANELS];
Cloud clouds[MAX_CLOUDS];
int active_clouds = 0;
int cloud_level = START_CLOUD_LEVEL;

int city_demand = 0;
int city_supplied = 0;
int panels_needed = 0;
int panel_inventory = 0;
int panels_placed = 0;

int cursor_x = GRID_WIDTH / 2;
int cursor_y = GRID_HEIGHT / 2;

int is_running = 0;
int exit_requested = 0;
int stop_reason = STOP_NONE;

long tick_count = 0;
long failure_count = 0;
long clean_actions = 0;
long repair_actions = 0;
double total_energy_wh = 0.0;
double total_watt_ticks = 0.0;

int low_power_active = 0;
double low_power_started_ms = 0.0;

char status_banner[128] = "Place solar panels, then press Enter to start.";

GridCell display_grid[GRID_HEIGHT][GRID_WIDTH];
char sidebar_text[GRID_HEIGHT][256];
char output_buffer[262144];
int output_length = 0;
HANDLE console_out;
int window_too_small = 0;
int was_too_small = 0;

int random_between(int min_val, int max_val)
{
    return min_val + rand() % (max_val - min_val + 1);
}

double current_time_ms(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER counter;
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart * 1000.0 / (double)freq.QuadPart;
}

void update_status(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(status_banner, sizeof(status_banner), format, args);
    va_end(args);
}

const char *get_zone_name(char zone_type)
{
    if (zone_type == 'R') {
        return "Residential";
    }
    if (zone_type == 'H') {
        return "Hospital";
    }
    return "Industrial";
}

int can_place_zone(int candidate_x, int candidate_y, int placed_so_far)
{
    int index;
    for (index = 0; index < placed_so_far; index++) {
        if (candidate_x <= zones[index].x + ZONE_WIDTH &&
            candidate_x + ZONE_WIDTH >= zones[index].x &&
            candidate_y <= zones[index].y + ZONE_HEIGHT &&
            candidate_y + ZONE_HEIGHT >= zones[index].y) {
            return 0;
        }
    }
    return 1;
}

void build_city_layout(void)
{
    const char zone_types[TOTAL_ZONES] = { 'R', 'R', 'R', 'R', 'H', 'H', 'I', 'I', 'I' };
    int index, attempt, layout_ok, placed, x, y;
    int res_count = 0, hosp_count = 0, ind_count = 0;
    Zone *zone;

    while (1) {
        layout_ok = 1;
        for (index = 0; index < TOTAL_ZONES && layout_ok; index++) {
            placed = 0;
            for (attempt = 0; attempt < 3000; attempt++) {
                x = random_between(0, GRID_WIDTH - ZONE_WIDTH);
                y = random_between(0, GRID_HEIGHT - ZONE_HEIGHT);
                if (can_place_zone(x, y, index)) {
                    zones[index].x = x;
                    zones[index].y = y;
                    placed = 1;
                    break;
                }
            }
            if (!placed) {
                layout_ok = 0;
            }
        }
        if (layout_ok) {
            break;
        }
    }

    for (index = 0; index < TOTAL_ZONES; index++) {
        zone = &zones[index];
        zone->width = ZONE_WIDTH;
        zone->height = ZONE_HEIGHT;
        zone->type = zone_types[index];
        zone->supplied = 0;
        if (zone->type == 'R') {
            zone->demand = random_between(10, 40);
            snprintf(zone->id, sizeof(zone->id), "R%d", ++res_count);
        } else if (zone->type == 'H') {
            zone->demand = random_between(20, 50);
            snprintf(zone->id, sizeof(zone->id), "H%d", ++hosp_count);
        } else {
            zone->demand = random_between(50, 200);
            snprintf(zone->id, sizeof(zone->id), "I%d", ++ind_count);
        }
    }

    for (y = 0; y < GRID_HEIGHT; y++) {
        for (x = 0; x < GRID_WIDTH; x++) {
            cell_type[y][x] = CELL_EMPTY;
            cell_zone_id[y][x] = -1;
            cell_panel_id[y][x] = -1;
        }
    }

    for (index = 0; index < TOTAL_ZONES; index++) {
        for (y = zones[index].y; y < zones[index].y + ZONE_HEIGHT; y++) {
            for (x = zones[index].x; x < zones[index].x + ZONE_WIDTH; x++) {
                cell_type[y][x] = CELL_ZONE;
                cell_zone_id[y][x] = index;
            }
        }
    }

    city_demand = 0;
    for (index = 0; index < TOTAL_ZONES; index++) {
        city_demand += zones[index].demand;
    }

    panels_needed = (city_demand + FULL_PANEL_WATTS - 1) / FULL_PANEL_WATTS;
    panel_inventory = (panels_needed * 110 + 99) / 100;
    if (panel_inventory > MAX_PANELS) {
        panel_inventory = MAX_PANELS;
    }
}

void spawn_initial_clouds(void)
{
    int index;
    const CloudSetting *setting = &CLOUD_SETTINGS[cloud_level - 1];
    active_clouds = setting->count;
    for (index = 0; index < active_clouds; index++) {
        clouds[index].width = random_between(setting->min_width, setting->max_width);
        clouds[index].height = random_between(setting->min_height, setting->max_height);
        clouds[index].x = random_between(-clouds[index].width, GRID_WIDTH - 1);
        clouds[index].y = random_between(0, GRID_HEIGHT - clouds[index].height);
    }
}

void change_cloud_level(int new_level)
{
    int index, target_count;
    const CloudSetting *setting;

    if (new_level < MIN_CLOUD_LEVEL) {
        new_level = MIN_CLOUD_LEVEL;
    }
    if (new_level > MAX_CLOUD_LEVEL) {
        new_level = MAX_CLOUD_LEVEL;
    }
    cloud_level = new_level;
    setting = &CLOUD_SETTINGS[cloud_level - 1];
    target_count = setting->count;

    for (index = 0; index < active_clouds && index < target_count; index++) {
        clouds[index].width = random_between(setting->min_width, setting->max_width);
        clouds[index].height = random_between(setting->min_height, setting->max_height);
        if (clouds[index].y + clouds[index].height > GRID_HEIGHT) {
            clouds[index].y = GRID_HEIGHT - clouds[index].height;
        }
    }
    for (index = active_clouds; index < target_count; index++) {
        clouds[index].width = random_between(setting->min_width, setting->max_width);
        clouds[index].height = random_between(setting->min_height, setting->max_height);
        clouds[index].x = random_between(-clouds[index].width, GRID_WIDTH - 1);
        clouds[index].y = random_between(0, GRID_HEIGHT - clouds[index].height);
    }
    active_clouds = target_count;
}

void move_clouds(void)
{
    int index;
    const CloudSetting *setting = &CLOUD_SETTINGS[cloud_level - 1];
    for (index = 0; index < active_clouds; index++) {
        clouds[index].x++;
        if (clouds[index].x >= GRID_WIDTH) {
            clouds[index].width = random_between(setting->min_width, setting->max_width);
            clouds[index].height = random_between(setting->min_height, setting->max_height);
            clouds[index].x = -clouds[index].width;
            clouds[index].y = random_between(0, GRID_HEIGHT - clouds[index].height);
        }
    }
}

int is_point_in_cloud(int x, int y)
{
    int index;
    for (index = 0; index < active_clouds; index++) {
        if (x >= clouds[index].x && x < clouds[index].x + clouds[index].width &&
            y >= clouds[index].y && y < clouds[index].y + clouds[index].height) {
            return 1;
        }
    }
    return 0;
}

int get_zone_proximity(Zone *zone, int panel_x, int panel_y)
{
    int gap_x = 0, gap_y = 0, distance;
    if (panel_x < zone->x) {
        gap_x = zone->x - panel_x;
    } else if (panel_x > zone->x + zone->width - 1) {
        gap_x = panel_x - (zone->x + zone->width - 1);
    }
    if (panel_y < zone->y) {
        gap_y = zone->y - panel_y;
    } else if (panel_y > zone->y + zone->height - 1) {
        gap_y = panel_y - (zone->y + zone->height - 1);
    }
    distance = gap_x + gap_y;
    if (distance == 1) {
        return 100;
    }
    if (distance == 2) {
        return 50;
    }
    return 0;
}

void recalculate_power(void)
{
    int index, zone_idx;
    int weights[TOTAL_ZONES];
    int zone_share[TOTAL_ZONES];
    int base_watts, best_weight, weight_sum, usable_watts;
    int assigned, leftover, target_weight, headroom, added;
    Panel *panel;

    for (zone_idx = 0; zone_idx < TOTAL_ZONES; zone_idx++) {
        zones[zone_idx].supplied = 0;
    }
    panels_placed = 0;

    for (index = 0; index < MAX_PANELS; index++) {
        panel = &panels[index];
        if (!panel->placed) {
            continue;
        }
        panels_placed++;

        if (panel->failed) {
            base_watts = 0;
        } else if (panel->dust <= 25) {
            base_watts = WATTS_CLEAN;
        } else if (panel->dust <= 50) {
            base_watts = WATTS_DUSTY;
        } else if (panel->dust <= 75) {
            base_watts = WATTS_HEAVY;
        } else {
            base_watts = WATTS_VERY_DUSTY;
        }

        panel->under_cloud = is_point_in_cloud(panel->x, panel->y);
        panel->output = panel->under_cloud ? (base_watts / 2) : base_watts;

        best_weight = 0;
        weight_sum = 0;
        for (zone_idx = 0; zone_idx < TOTAL_ZONES; zone_idx++) {
            weights[zone_idx] = get_zone_proximity(&zones[zone_idx], panel->x, panel->y);
            if (weights[zone_idx] > best_weight) {
                best_weight = weights[zone_idx];
            }
            weight_sum += weights[zone_idx];
        }

        panel->connected = (best_weight > 0);
        if (!panel->connected || panel->output <= 0) {
            continue;
        }

        usable_watts = panel->output * best_weight / 100;
        if (usable_watts <= 0) {
            continue;
        }

        assigned = 0;
        for (zone_idx = 0; zone_idx < TOTAL_ZONES; zone_idx++) {
            zone_share[zone_idx] = usable_watts * weights[zone_idx] / weight_sum;
            assigned += zone_share[zone_idx];
        }
        leftover = usable_watts - assigned;
        for (target_weight = 100; target_weight >= 50 && leftover > 0; target_weight -= 50) {
            for (zone_idx = 0; zone_idx < TOTAL_ZONES && leftover > 0; zone_idx++) {
                if (weights[zone_idx] == target_weight) {
                    zone_share[zone_idx]++;
                    leftover--;
                }
            }
        }

        for (zone_idx = 0; zone_idx < TOTAL_ZONES; zone_idx++) {
            headroom = zones[zone_idx].demand - zones[zone_idx].supplied;
            added = (zone_share[zone_idx] < headroom) ? zone_share[zone_idx] : headroom;
            if (added > 0) {
                zones[zone_idx].supplied += added;
            }
        }
    }

    city_supplied = 0;
    for (zone_idx = 0; zone_idx < TOTAL_ZONES; zone_idx++) {
        city_supplied += zones[zone_idx].supplied;
    }
}

double city_supply_percent(void)
{
    if (city_demand <= 0) {
        return 0.0;
    }
    return (double)city_supplied * 100.0 / (double)city_demand;
}

void place_panel_at_cursor(void)
{
    int slot;
    if (cell_type[cursor_y][cursor_x] == CELL_ZONE) {
        update_status("Cannot place a panel inside a zone.");
        return;
    }
    if (cell_type[cursor_y][cursor_x] == CELL_PANEL) {
        update_status("That cell already has a panel.");
        return;
    }
    if (panels_placed >= panel_inventory) {
        update_status("No panels left in inventory (%d).", panel_inventory);
        return;
    }

    for (slot = 0; slot < MAX_PANELS; slot++) {
        if (!panels[slot].placed) {
            break;
        }
    }
    if (slot == MAX_PANELS) {
        update_status("No panel slots available.");
        return;
    }

    memset(&panels[slot], 0, sizeof(panels[slot]));
    panels[slot].placed = 1;
    panels[slot].x = cursor_x;
    panels[slot].y = cursor_y;
    cell_type[cursor_y][cursor_x] = CELL_PANEL;
    cell_panel_id[cursor_y][cursor_x] = slot;
    update_status("Panel placed at (%d,%d).", cursor_x, cursor_y);
    recalculate_power();
}

void remove_panel_at_cursor(void)
{
    int slot = cell_panel_id[cursor_y][cursor_x];
    if (cell_type[cursor_y][cursor_x] != CELL_PANEL || slot < 0) {
        update_status("No panel to remove here.");
        return;
    }
    panels[slot].placed = 0;
    cell_type[cursor_y][cursor_x] = CELL_EMPTY;
    cell_panel_id[cursor_y][cursor_x] = -1;
    update_status("Panel removed from (%d,%d); returned to inventory.", cursor_x, cursor_y);
    recalculate_power();
}

void clean_panel_at_cursor(void)
{
    int slot = cell_panel_id[cursor_y][cursor_x];
    if (cell_type[cursor_y][cursor_x] != CELL_PANEL || slot < 0) {
        update_status("No panel to clean here.");
        return;
    }
    if (panels[slot].failed) {
        update_status("Failed panel cannot be cleaned - repair it (R).");
        return;
    }
    panels[slot].dust = 0;
    clean_actions++;
    update_status("Panel at (%d,%d) cleaned.", cursor_x, cursor_y);
    recalculate_power();
}

void repair_panel_at_cursor(void)
{
    int slot = cell_panel_id[cursor_y][cursor_x];
    if (cell_type[cursor_y][cursor_x] != CELL_PANEL || slot < 0) {
        update_status("No panel to repair here.");
        return;
    }
    if (!panels[slot].failed) {
        update_status("Panel is not failed; nothing to repair.");
        return;
    }
    panels[slot].failed = 0;
    panels[slot].dust = 0;
    panels[slot].ticks_alive = 0;
    repair_actions++;
    update_status("Panel at (%d,%d) repaired.", cursor_x, cursor_y);
    recalculate_power();
}

void advance_simulation_tick(void)
{
    int index, break_chance;
    Panel *panel;

    tick_count++;
    move_clouds();

    for (index = 0; index < MAX_PANELS; index++) {
        panel = &panels[index];
        if (!panel->placed || panel->failed) {
            continue;
        }
        panel->ticks_alive++;
        if (rand() % 100 < DUST_BUILDUP_CHANCE && panel->dust < 100) {
            panel->dust++;
        }
        break_chance = (panel->dust <= 75) ? NORMAL_FAIL_RATE : DUSTY_FAIL_RATE;
        if (rand() % 1000 < break_chance) {
            panel->failed = 1;
            failure_count++;
        }
    }

    recalculate_power();

    total_watt_ticks += city_supplied;
    total_energy_wh += (double)city_supplied * TICK_DURATION_SEC / 3600.0;
}

void append_output(const char *text)
{
    int length = (int)strlen(text);
    if (output_length + length < (int)sizeof(output_buffer)) {
        memcpy(output_buffer + output_length, text, length);
        output_length += length;
    }
}

void append_output_fmt(const char *format, ...)
{
    char temp[512];
    va_list args;
    va_start(args, format);
    vsnprintf(temp, sizeof(temp), format, args);
    va_end(args);
    append_output(temp);
}

void write_sidebar_line(int row, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(sidebar_text[row], sizeof(sidebar_text[row]), format, args);
    va_end(args);
}

int get_panel_color(Panel *panel)
{
    if (panel->failed) {
        return 196;
    }
    if (!panel->connected) {
        return 244;
    }
    if (panel->dust <= 25) {
        return 40;
    }
    if (panel->dust <= 50) {
        return 226;
    }
    if (panel->dust <= 75) {
        return 208;
    }
    return 202;
}

void build_display_grid(void)
{
    int x, y, index, row, col, style_idx, zone_color;
    char demand_label[8];
    Zone *zone;
    Panel *panel;
    GridCell *cell;

    for (y = 0; y < GRID_HEIGHT; y++) {
        for (x = 0; x < GRID_WIDTH; x++) {
            cell = &display_grid[y][x];
            cell->has_cloud_bg = 0;
            cell->selected = 0;
            if (is_point_in_cloud(x, y)) {
                cell->symbol[0] = '~';
                cell->symbol[1] = '\0';
                cell->fg_color = 51;
            } else {
                cell->symbol[0] = '.';
                cell->symbol[1] = '\0';
                cell->fg_color = 240;
            }
        }
    }

    for (index = 0; index < TOTAL_ZONES; index++) {
        zone = &zones[index];
        style_idx = (zone->type == 'R') ? 0 : (zone->type == 'H') ? 1 : 2;
        zone_color = (zone->supplied >= zone->demand) ? 118 : 226;
        snprintf(demand_label, sizeof(demand_label), "%04dW", zone->demand);

        for (row = 0; row < ZONE_HEIGHT; row++) {
            for (col = 0; col < ZONE_WIDTH; col++) {
                cell = &display_grid[zone->y + row][zone->x + col];
                cell->fg_color = zone_color;
                cell->has_cloud_bg = 0;
                cell->selected = 0;
                if (row == 0) {
                    if (col == 0) {
                        strcpy(cell->symbol, BOX_STYLES[style_idx][0]);
                    } else if (col == ZONE_WIDTH - 1) {
                        strcpy(cell->symbol, BOX_STYLES[style_idx][1]);
                    } else {
                        strcpy(cell->symbol, BOX_STYLES[style_idx][4]);
                    }
                } else if (row == ZONE_HEIGHT - 1) {
                    if (col == 0) {
                        strcpy(cell->symbol, BOX_STYLES[style_idx][2]);
                    } else if (col == ZONE_WIDTH - 1) {
                        strcpy(cell->symbol, BOX_STYLES[style_idx][3]);
                    } else {
                        strcpy(cell->symbol, BOX_STYLES[style_idx][4]);
                    }
                } else if (col == 0 || col == ZONE_WIDTH - 1) {
                    strcpy(cell->symbol, BOX_STYLES[style_idx][5]);
                } else if (row == 2 && col == ZONE_WIDTH / 2) {
                    cell->symbol[0] = zone->type;
                    cell->symbol[1] = '\0';
                } else if (row == 4 && col >= 2 && col <= 6) {
                    cell->symbol[0] = demand_label[col - 2];
                    cell->symbol[1] = '\0';
                } else {
                    cell->symbol[0] = ' ';
                    cell->symbol[1] = '\0';
                }
            }
        }
    }

    for (index = 0; index < MAX_PANELS; index++) {
        panel = &panels[index];
        if (!panel->placed) {
            continue;
        }
        cell = &display_grid[panel->y][panel->x];
        cell->symbol[0] = panel->failed ? 'X' : '#';
        cell->symbol[1] = '\0';
        cell->fg_color = get_panel_color(panel);
        cell->has_cloud_bg = panel->under_cloud ? 1 : 0;
        cell->selected = 0;
    }

    display_grid[cursor_y][cursor_x].selected = 1;
}

void build_sidebar(double now_ms)
{
    int index, panel_index, zone_index, city_color;
    double city_percent, seconds_left, zone_percent;
    Zone *zone;
    Panel *panel;
    const char *condition;

    city_percent = city_supply_percent();
    city_color = (city_percent >= REQUIRED_SUPPLY_PCT) ? 118 : 196;
    if (!is_running || !low_power_active) {
        seconds_left = LOW_POWER_TIMEOUT_MS / 1000.0;
    } else {
        seconds_left = (LOW_POWER_TIMEOUT_MS - (now_ms - low_power_started_ms)) / 1000.0;
        if (seconds_left < 0.0) {
            seconds_left = 0.0;
        }
    }

    memset(sidebar_text, 0, sizeof(sidebar_text));

    write_sidebar_line(0, "\x1b[1;37m ZONE POWER PANEL\x1b[0m");
    write_sidebar_line(1, "\x1b[4m ID  Type        Supplied/Req.     %%\x1b[0m");
    for (index = 0; index < TOTAL_ZONES; index++) {
        zone = &zones[index];
        zone_percent = zone->demand > 0 ? zone->supplied * 100.0 / zone->demand : 0.0;
        write_sidebar_line(2 + index, " \x1b[38;5;%dm%-3s %-11s %04dW/%04dW %5.1f%%\x1b[0m",
                           (zone->supplied >= zone->demand) ? 118 : 226,
                           zone->id, get_zone_name(zone->type), zone->supplied, zone->demand, zone_percent);
    }

    write_sidebar_line(12, " CITY: \x1b[1;38;5;%dm%04dW / %04dW (%.1f%%)\x1b[0m",
                       city_color, city_supplied, city_demand, city_percent);
    if (is_running) {
        write_sidebar_line(13, " \x1b[1;32mSIMULATION RUNNING\x1b[0m");
    } else {
        write_sidebar_line(13, " \x1b[1;33mSETUP - press Enter to start\x1b[0m");
    }
    write_sidebar_line(14, " Failure timer: \x1b[1;38;5;%dm%4.1f s\x1b[0m (<70%% for 20 s)",
                       low_power_active ? 196 : 118, seconds_left);
    write_sidebar_line(15, " Cloud aggression: \x1b[1;36m%d/%d\x1b[0m  (+ / -)", cloud_level, MAX_CLOUD_LEVEL);
    write_sidebar_line(16, " Panels: %d/%d installed, %d free",
                       panels_placed, panel_inventory, panel_inventory - panels_placed);
    write_sidebar_line(17, " Required (clean): %d panels", panels_needed);
    write_sidebar_line(18, " Ticks: %ld  Time: %.2f s", tick_count, tick_count * TICK_DURATION_SEC);
    write_sidebar_line(19, " Energy: %.4f Wh", total_energy_wh);

    write_sidebar_line(21, "\x1b[1;37m SELECTED CELL (%d,%d)\x1b[0m", cursor_x, cursor_y);
    panel_index = cell_panel_id[cursor_y][cursor_x];
    zone_index = cell_zone_id[cursor_y][cursor_x];
    if (panel_index >= 0 && panels[panel_index].placed) {
        panel = &panels[panel_index];
        if (panel->failed) {
            condition = "FAILED";
        } else if (panel->dust <= 25) {
            condition = "Clean";
        } else if (panel->dust <= 50) {
            condition = "Dusty";
        } else if (panel->dust <= 75) {
            condition = "Heavily dusty";
        } else {
            condition = "Very dusty";
        }
        write_sidebar_line(22, " Panel: %s, dust %d%%", condition, panel->dust);
        write_sidebar_line(23, " Output: %d W%s%s", panel->output,
                           panel->under_cloud ? " (cloud)" : "",
                           panel->connected ? "" : " (NOT CONNECTED)");
    } else if (zone_index >= 0) {
        write_sidebar_line(22, " Zone %s (%s), %d W",
                           zones[zone_index].id,
                           get_zone_name(zones[zone_index].type),
                           zones[zone_index].demand);
    } else {
        write_sidebar_line(22, " Empty cell");
    }

    write_sidebar_line(25, "\x1b[1;37m CONTROLS\x1b[0m");
    write_sidebar_line(26, " W/A/S/D move   P place   X remove");
    write_sidebar_line(27, " C clean   R repair");
    write_sidebar_line(28, " + / -  cloud aggression");
    write_sidebar_line(29, " Enter start   Q quit");

    write_sidebar_line(31, "\x1b[1;37m LEGEND\x1b[0m");
    write_sidebar_line(32, " \x1b[38;5;118mLime\x1b[0m zone = supplied, \x1b[38;5;226myellow\x1b[0m = shortage");
    write_sidebar_line(33, " \x1b[38;5;40m#\x1b[0m clean \x1b[38;5;226m#\x1b[0m dusty \x1b[38;5;208m#\x1b[0m heavy \x1b[38;5;202m#\x1b[0m very dusty");
    write_sidebar_line(34, " \x1b[38;5;196mX\x1b[0m failed  \x1b[38;5;244m#\x1b[0m grey = no zone connection");
    write_sidebar_line(35, " \x1b[38;5;51m~\x1b[0m cloud  \x1b[46m\x1b[38;5;40m#\x1b[0m panel under cloud");
    write_sidebar_line(36, " Boxes: R single, H double, I heavy");
}

void draw_frame(double now_ms)
{
    int x, y;
    int cols = MIN_CONSOLE_COLS, rows = MIN_CONSOLE_ROWS;
    int last_fg, last_bg, last_selected;
    CONSOLE_SCREEN_BUFFER_INFO console_info;
    GridCell *cell;

    if (GetConsoleScreenBufferInfo(console_out, &console_info)) {
        cols = console_info.srWindow.Right - console_info.srWindow.Left + 1;
        rows = console_info.srWindow.Bottom - console_info.srWindow.Top + 1;
    }

    output_length = 0;

    if (cols < MIN_CONSOLE_COLS || rows < MIN_CONSOLE_ROWS) {
        window_too_small = 1;
        was_too_small = 1;
        append_output_fmt("\x1b[0m\x1b[2J\x1b[H Console window is too small.\n\n"
                          " Need at least %d x %d characters, currently %d x %d.\n"
                          " Maximize the window or zoom out (Ctrl + minus / smaller font).\n"
                          " The simulation is paused until the window is large enough.\n",
                          MIN_CONSOLE_COLS, MIN_CONSOLE_ROWS, cols, rows);
        fwrite(output_buffer, 1, output_length, stdout);
        fflush(stdout);
        return;
    }

    window_too_small = 0;
    if (was_too_small) {
        append_output("\x1b[0m\x1b[2J");
        was_too_small = 0;
    }

    build_display_grid();
    build_sidebar(now_ms);

    append_output("\x1b[H\x1b[0m");
    append_output("\x1b[1;36m SOLAR CITY GRID SIMULATOR\x1b[0m\x1b[K\n");
    append_output_fmt(" %s\x1b[K\n", status_banner);

    for (y = 0; y < GRID_HEIGHT; y++) {
        last_fg = -99;
        last_bg = -1;
        last_selected = -1;
        for (x = 0; x < GRID_WIDTH; x++) {
            cell = &display_grid[y][x];
            if (cell->fg_color != last_fg ||
                cell->has_cloud_bg != last_bg ||
                cell->selected != last_selected) {
                last_fg = cell->fg_color;
                last_bg = cell->has_cloud_bg;
                last_selected = cell->selected;
                append_output("\x1b[0m");
                if (cell->selected) {
                    append_output("\x1b[7m");
                }
                if (cell->has_cloud_bg) {
                    append_output("\x1b[46m");
                }
                if (cell->fg_color >= 0) {
                    append_output_fmt("\x1b[38;5;%dm", cell->fg_color);
                }
            }
            append_output(cell->symbol);
        }
        append_output("\x1b[0m   ");
        append_output(sidebar_text[y]);
        append_output("\x1b[0m\x1b[K\n");
    }
    append_output("\x1b[0m\x1b[J");

    fwrite(output_buffer, 1, output_length, stdout);
    fflush(stdout);
}

void process_key(int key, double now_ms, double *last_tick_ms)
{
    if (key == 0 || key == 224) {
        (void)_getch();
        return;
    }

    switch (toupper((unsigned char)key)) {
    case 'W':
        if (cursor_y > 0) {
            cursor_y--;
        }
        break;
    case 'S':
        if (cursor_y < GRID_HEIGHT - 1) {
            cursor_y++;
        }
        break;
    case 'A':
        if (cursor_x > 0) {
            cursor_x--;
        }
        break;
    case 'D':
        if (cursor_x < GRID_WIDTH - 1) {
            cursor_x++;
        }
        break;
    case 'P':
        place_panel_at_cursor();
        break;
    case 'X':
        remove_panel_at_cursor();
        break;
    case 'C':
        clean_panel_at_cursor();
        break;
    case 'R':
        repair_panel_at_cursor();
        break;
    case '+':
    case '=':
        if (cloud_level < MAX_CLOUD_LEVEL) {
            change_cloud_level(cloud_level + 1);
            update_status("Cloud aggression set to %d.", cloud_level);
        } else {
            update_status("Cloud aggression is already at maximum (5).");
        }
        recalculate_power();
        break;
    case '-':
    case '_':
        if (cloud_level > MIN_CLOUD_LEVEL) {
            change_cloud_level(cloud_level - 1);
            update_status("Cloud aggression set to %d.", cloud_level);
        } else {
            update_status("Cloud aggression is already at minimum (1).");
        }
        recalculate_power();
        break;
    case 13:
    case 10:
        if (!is_running) {
            is_running = 1;
            low_power_active = 0;
            *last_tick_ms = now_ms;
            update_status("Simulation started.");
        }
        break;
    case 'Q':
        stop_reason = STOP_BY_USER;
        is_running = 0;
        exit_requested = 1;
        break;
    default:
        break;
    }
}

void show_final_report(void)
{
    printf("\x1b[0m\x1b[2J\x1b[H\x1b[?25h");
    printf("==============================================================\n");
    printf("                 SOLAR CITY GRID SIMULATOR\n");
    printf("                    FINAL SIMULATION REPORT\n");
    printf("==============================================================\n\n");

    if (stop_reason == STOP_LOW_POWER) {
        printf(" End reason            : FAILURE - power supply stayed below %d%% for 20 seconds\n", REQUIRED_SUPPLY_PCT);
    } else {
        printf(" End reason            : Stopped by the user (Q)\n");
    }

    printf(" Simulation ticks      : %ld  (%.2f s of simulated time)\n", tick_count, tick_count * TICK_DURATION_SEC);
    printf(" Panels installed      : %d\n", panels_placed);
    printf(" Panels failed (events): %ld\n", failure_count);
    printf(" Cleaning actions      : %ld\n", clean_actions);
    printf(" Repair actions        : %ld\n", repair_actions);
    printf(" Total energy supplied : %.4f Wh  (%.0f watt-ticks)\n", total_energy_wh, total_watt_ticks);
    printf(" Final supply          : %.1f%%  (%d W of %d W)\n", city_supply_percent(), city_supplied, city_demand);
    printf("\n==============================================================\n");
    printf("\n Press any key to exit...\n");
    fflush(stdout);
    (void)_getch();
}

int main(void)
{
    DWORD console_mode = 0;
    double last_draw_ms = 0.0, last_tick_ms = 0.0, now_ms, prev_ms, elapsed_ms;
    int catchup_steps;

    system("mode con: cols=125 lines=50");
    SetConsoleOutputCP(CP_UTF8);
    console_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetConsoleMode(console_out, &console_mode)) {
        SetConsoleMode(console_out, console_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    srand((unsigned)time(NULL) ^ (unsigned)GetTickCount());
    memset(panels, 0, sizeof(panels));

    build_city_layout();
    spawn_initial_clouds();
    recalculate_power();

    printf("\x1b[2J\x1b[H\x1b[?25l");
    prev_ms = current_time_ms();

    while (!exit_requested) {
        now_ms = current_time_ms();
        elapsed_ms = now_ms - prev_ms;
        prev_ms = now_ms;

        while (_kbhit() && !exit_requested) {
            process_key(_getch(), now_ms, &last_tick_ms);
        }

        if (is_running) {
            if (window_too_small) {
                last_tick_ms = now_ms;
                if (low_power_active) {
                    low_power_started_ms += elapsed_ms;
                }
            } else {
                catchup_steps = 0;
                while (now_ms - last_tick_ms >= SIM_TICK_MS && catchup_steps < 8) {
                    advance_simulation_tick();
                    last_tick_ms += SIM_TICK_MS;
                    catchup_steps++;
                }
                if (catchup_steps == 8) {
                    last_tick_ms = now_ms;
                }

                if (city_supplied * 100 < REQUIRED_SUPPLY_PCT * city_demand) {
                    if (!low_power_active) {
                        low_power_active = 1;
                        low_power_started_ms = now_ms;
                    }
                    if (now_ms - low_power_started_ms >= LOW_POWER_TIMEOUT_MS) {
                        stop_reason = STOP_LOW_POWER;
                        is_running = 0;
                        exit_requested = 1;
                    }
                } else {
                    low_power_active = 0;
                }
            }
        }

        if (now_ms - last_draw_ms >= SCREEN_REFRESH_MS) {
            draw_frame(now_ms);
            last_draw_ms = now_ms;
        }
        Sleep(KEY_POLL_MS);
    }

    draw_frame(current_time_ms());
    Sleep(400);
    show_final_report();
    return 0;
}
