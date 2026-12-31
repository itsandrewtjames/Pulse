// The icon in the desktop's bar and the menu behind it, over D-Bus as KDE made it up (StatusNotifierItem and
// com.canonical.dbusmenu). Most bars know it; GNOME needs an extension.
#include "icons.h"
#include "settings.h"
#include <math.h>

#define WATCHER "org.kde.StatusNotifierWatcher"
#define ITEM "org.kde.StatusNotifierItem"
#define MENU "com.canonical.dbusmenu"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define ITEM_PATH "/StatusNotifierItem"
#define MENU_PATH "/MenuBar"

typedef struct { int32_t id; uint32_t key, mods; char *label; } Row; // without a label it is a line between others
static Row rows[32];
static int row_count;
static char *menu_text;
static uint32_t revision = 1, drawn_ink;
static uint64_t shown;    // 0 not at all, 1, or 2 when nothing is kept of what is copied
static bool there, listens;

// --- Writing values

typedef DBusMessageIter It;

static void add(It *to, int type, const void *value) { dbus_message_iter_append_basic(to, type, value); }
static void add_text(It *to, const char *text) { add(to, DBUS_TYPE_STRING, &text); }

// Opens a variant that holds `type`, and an array in it when `of` tells of what.
static void value_text(It *to, const char *text) {
    It v;
    dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, "s", &v);
    add_text(&v, text);
    dbus_message_iter_close_container(to, &v);
}

static void value(It *to, const char *signature, const void *of) {
    It v;
    dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, signature, &v);
    add(&v, *signature, of);
    dbus_message_iter_close_container(to, &v);
}

static void entry_open(It *list, It *entry, const char *key) {
    dbus_message_iter_open_container(list, DBUS_TYPE_DICT_ENTRY, NULL, entry);
    add_text(entry, key);
}

// --- The icon

static uint32_t ink(void) {
    // GNOME's bar is dark whatever the apps are.
    bool light = bloodcast_desktop() != DESKTOP_GNOME && bloodcast_desktop_colors() >> 24;
    return light ? 0x232629 : 0xFFFFFF;
}

static void add_pictures(It *to) {
    static const int sizes[] = { 16, 22, 24, 32, 48, 64 };
    It v, all;
    dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, "a(iiay)", &v);
    dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "(iiay)", &all);
    drawn_ink = ink();
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        int32_t side = sizes[i];
        size_t len = (size_t)side * (size_t)side * 4;
        uint8_t *px = calloc(1, len);
        if (!px || !bloodcast_glyph("bloodcast", (float)side, 1, drawn_ink, (size_t)side, false, px)) { free(px); continue; }
        for (size_t at = 0; at < len; at += 4) {
            uint8_t alpha = shown == 2 ? px[at + 3] / 2 : px[at + 3];
            px[at + 3] = px[at + 2], px[at + 2] = px[at + 1], px[at + 1] = px[at], px[at] = alpha;
        }
        It one, bytes;
        dbus_message_iter_open_container(&all, DBUS_TYPE_STRUCT, NULL, &one);
        add(&one, DBUS_TYPE_INT32, &side), add(&one, DBUS_TYPE_INT32, &side);
        dbus_message_iter_open_container(&one, DBUS_TYPE_ARRAY, "y", &bytes);
        dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &px, (int)len);
        dbus_message_iter_close_container(&one, &bytes);
        dbus_message_iter_close_container(&all, &one);
        free(px);
    }
    dbus_message_iter_close_container(&v, &all);
    dbus_message_iter_close_container(to, &v);
}

static void add_tip(It *to) {
    It v, tip, none;
    dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &v);
    dbus_message_iter_open_container(&v, DBUS_TYPE_STRUCT, NULL, &tip);
    add_text(&tip, "");
    dbus_message_iter_open_container(&tip, DBUS_TYPE_ARRAY, "(iiay)", &none);
    dbus_message_iter_close_container(&tip, &none);
    add_text(&tip, "Omakey");
    char *paused = shown == 2 ? W("Clipboard history is paused") : strdup("");
    add_text(&tip, paused);
    free(paused);
    dbus_message_iter_close_container(&v, &tip);
    dbus_message_iter_close_container(to, &v);
}

static const char *const item_has[] = { "Category", "Id", "Title", "Status", "WindowId", "IconName", "IconPixmap", "ToolTip", "ItemIsMenu", "Menu" };

static bool add_item_value(It *to, const char *name) {
    if (!strcmp(name, "Category")) value_text(to, "ApplicationStatus");
    else if (!strcmp(name, "Id")) value_text(to, "omakey");
    else if (!strcmp(name, "Title")) value_text(to, "Omakey");
    else if (!strcmp(name, "Status")) value_text(to, shown ? "Active" : "Passive");
    else if (!strcmp(name, "WindowId")) value(to, "i", &(int32_t){ 0 });
    else if (!strcmp(name, "IconPixmap")) add_pictures(to);
    else if (!strcmp(name, "ToolTip")) add_tip(to);
    else if (!strcmp(name, "ItemIsMenu")) value(to, "b", &(dbus_bool_t){ FALSE });
    else if (!strcmp(name, "Menu")) value(to, "o", &(const char *){ MENU_PATH });
    // The bar gives one that it finds by name the right color itself. Dimmed, it is only among the pictures.
    else if (!strcmp(name, "IconName")) {
        char *file = shown == 2 ? NULL : bloodcast_theme_icon(bloodcast_icon_theme(), "omakey-symbolic", 24);
        value_text(to, file ? "omakey-symbolic" : "");
        free(file);
    } else return false;
    return true;
}

// --- The menu

static const Row *row_at(int32_t id) {
    for (int i = 0; i < row_count; i++) if (rows[i].id == id) return &rows[i];
    return NULL;
}

static void add_chord(It *to, const Row *r) {
    char key[8] = { (char)r->key };
    if (r->key == ' ') snprintf(key, sizeof key, "space");
    else if (r->key == ',') snprintf(key, sizeof key, "comma");
    else if (r->key >= 0xF700 && r->key <= 0xF703) {
        static const char *arrows[] = { "Up", "Down", "Left", "Right" };
        snprintf(key, sizeof key, "%s", arrows[r->key - 0xF700]);
    }
    else if (r->key >= 0xF704) snprintf(key, sizeof key, "F%u", r->key - 0xF703);
    It v, chords, one;
    dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, "aas", &v);
    dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "as", &chords);
    dbus_message_iter_open_container(&chords, DBUS_TYPE_ARRAY, "s", &one);
    if (r->mods & 8) add_text(&one, "Control");
    if (r->mods & 4) add_text(&one, "Alt");
    if (r->mods & 2) add_text(&one, "Shift");
    if (r->mods & 1) add_text(&one, "Super");
    add_text(&one, key);
    dbus_message_iter_close_container(&chords, &one);
    dbus_message_iter_close_container(&v, &chords);
    dbus_message_iter_close_container(to, &v);
}

// What makes up the row, or the whole menu for NULL.
static void add_row_values(It *to, const Row *r) {
    It list, entry;
    dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "{sv}", &list);
    if (!r) entry_open(&list, &entry, "children-display"), value_text(&entry, "submenu"), dbus_message_iter_close_container(&list, &entry);
    else if (!r->label) entry_open(&list, &entry, "type"), value_text(&entry, "separator"), dbus_message_iter_close_container(&list, &entry);
    else {
        entry_open(&list, &entry, "label"), value_text(&entry, r->label), dbus_message_iter_close_container(&list, &entry);
        if (r->key) entry_open(&list, &entry, "shortcut"), add_chord(&entry, r), dbus_message_iter_close_container(&list, &entry);
    }
    dbus_message_iter_close_container(to, &list);
}

static void add_layout(It *to, const Row *r, bool deeper) {
    It row, children;
    int32_t id = r ? r->id : 0;
    dbus_message_iter_open_container(to, DBUS_TYPE_STRUCT, NULL, &row);
    add(&row, DBUS_TYPE_INT32, &id);
    add_row_values(&row, r);
    dbus_message_iter_open_container(&row, DBUS_TYPE_ARRAY, "v", &children);
    for (int i = 0; !r && deeper && i < row_count; i++) {
        It v;
        dbus_message_iter_open_container(&children, DBUS_TYPE_VARIANT, "(ia{sv}av)", &v);
        add_layout(&v, &rows[i], false);
        dbus_message_iter_close_container(&children, &v);
    }
    dbus_message_iter_close_container(&row, &children);
    dbus_message_iter_close_container(to, &row);
}

static const char *const menu_has[] = { "Version", "TextDirection", "Status", "IconThemePath" };

static bool add_menu_value(It *to, const char *name) {
    if (!strcmp(name, "Version")) value(to, "u", &(uint32_t){ 3 });
    else if (!strcmp(name, "TextDirection")) value_text(to, bloodcast_from_right() ? "rtl" : "ltr");
    else if (!strcmp(name, "Status")) value_text(to, "normal");
    else if (!strcmp(name, "IconThemePath")) {
        It v, none;
        dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, "as", &v);
        dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &none);
        dbus_message_iter_close_container(&v, &none);
        dbus_message_iter_close_container(to, &v);
    } else return false;
    return true;
}

static void menu_event(int32_t id, const char *what) {
    const Row *r = row_at(id);
    if (r && r->label && !strcmp(what, "clicked")) bloodcast_choose((uint64_t)id);
}

// --- Being asked

static const char about_item[] =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
    "<node><interface name=\"" ITEM "\">"
    "<property name=\"Category\" type=\"s\" access=\"read\"/><property name=\"Id\" type=\"s\" access=\"read\"/><property name=\"Title\" type=\"s\" access=\"read\"/>"
    "<property name=\"Status\" type=\"s\" access=\"read\"/><property name=\"WindowId\" type=\"i\" access=\"read\"/><property name=\"IconName\" type=\"s\" access=\"read\"/>"
    "<property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\"/><property name=\"ToolTip\" type=\"(sa(iiay)ss)\" access=\"read\"/>"
    "<property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/><property name=\"Menu\" type=\"o\" access=\"read\"/>"
    "<method name=\"Activate\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/></method>"
    "<method name=\"SecondaryActivate\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/></method>"
    "<method name=\"ContextMenu\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/></method>"
    "<method name=\"Scroll\"><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/></method>"
    "<method name=\"ProvideXdgActivationToken\"><arg type=\"s\" direction=\"in\"/></method>"
    "<signal name=\"NewIcon\"/><signal name=\"NewToolTip\"/><signal name=\"NewStatus\"><arg type=\"s\"/></signal></interface></node>";
static const char about_menu[] =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
    "<node><interface name=\"" MENU "\">"
    "<property name=\"Version\" type=\"u\" access=\"read\"/><property name=\"TextDirection\" type=\"s\" access=\"read\"/><property name=\"Status\" type=\"s\" access=\"read\"/>"
    "<property name=\"IconThemePath\" type=\"as\" access=\"read\"/>"
    "<method name=\"GetLayout\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"as\" direction=\"in\"/><arg type=\"u\" direction=\"out\"/><arg type=\"(ia{sv}av)\" direction=\"out\"/></method>"
    "<method name=\"GetGroupProperties\"><arg type=\"ai\" direction=\"in\"/><arg type=\"as\" direction=\"in\"/><arg type=\"a(ia{sv})\" direction=\"out\"/></method>"
    "<method name=\"Event\"><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/><arg type=\"v\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/></method>"
    "<method name=\"EventGroup\"><arg type=\"a(isvu)\" direction=\"in\"/><arg type=\"ai\" direction=\"out\"/></method>"
    "<method name=\"AboutToShow\"><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
    "<method name=\"AboutToShowGroup\"><arg type=\"ai\" direction=\"in\"/><arg type=\"ai\" direction=\"out\"/><arg type=\"ai\" direction=\"out\"/></method>"
    "<signal name=\"LayoutUpdated\"><arg type=\"u\"/><arg type=\"i\"/></signal></interface></node>";

static void add_all(It *to, const char *const *names, size_t count, bool (*one)(It *, const char *)) {
    It list, entry;
    dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "{sv}", &list);
    for (size_t i = 0; i < count; i++) entry_open(&list, &entry, names[i]), one(&entry, names[i]), dbus_message_iter_close_container(&list, &entry);
    dbus_message_iter_close_container(to, &list);
}

static DBusHandlerResult answer(DBusConnection *bus, DBusMessage *call, DBusMessage *with) {
    if (with && !dbus_message_get_no_reply(call)) dbus_connection_send(bus, with, NULL);
    if (with) dbus_message_unref(with);
    return DBUS_HANDLER_RESULT_HANDLED;
}

// What both objects have. NULL when it was something else.
static DBusMessage *common(DBusMessage *call, const char *about, const char *const *names, size_t count, bool (*one)(It *, const char *)) {
    const char *of = "", *name = "";
    It to;
    if (dbus_message_is_method_call(call, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        DBusMessage *with = dbus_message_new_method_return(call);
        dbus_message_append_args(with, DBUS_TYPE_STRING, &about, DBUS_TYPE_INVALID);
        return with;
    }
    if (dbus_message_is_method_call(call, PROPERTIES, "GetAll")) {
        DBusMessage *with = dbus_message_new_method_return(call);
        dbus_message_iter_init_append(with, &to);
        add_all(&to, names, count, one);
        return with;
    }
    if (dbus_message_is_method_call(call, PROPERTIES, "Get") && dbus_message_get_args(call, NULL, DBUS_TYPE_STRING, &of, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)) {
        DBusMessage *with = dbus_message_new_method_return(call);
        dbus_message_iter_init_append(with, &to);
        if (one(&to, name)) return with;
        dbus_message_unref(with);
        return dbus_message_new_error(call, DBUS_ERROR_UNKNOWN_PROPERTY, "There is no such property");
    }
    return NULL;
}

static DBusHandlerResult item_asked(DBusConnection *bus, DBusMessage *call, void *unused) {
    (void)unused;
    if (dbus_message_get_type(call) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    DBusMessage *with = common(call, about_item, item_has, sizeof item_has / sizeof *item_has, add_item_value);
    if (with) return answer(bus, call, with);
    const char *what = dbus_message_get_member(call), *token = NULL;
    if (!strcmp(what, "ProvideXdgActivationToken") && dbus_message_get_args(call, NULL, DBUS_TYPE_STRING, &token, DBUS_TYPE_INVALID)) bloodcast_give_front(token);
    else if (!strcmp(what, "Activate") || !strcmp(what, "SecondaryActivate")) bloodcast_choose(MENU_OPEN);
    else if (strcmp(what, "ContextMenu") && strcmp(what, "Scroll")) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    return answer(bus, call, dbus_message_new_method_return(call));
}

static DBusHandlerResult menu_asked(DBusConnection *bus, DBusMessage *call, void *unused) {
    (void)unused;
    if (dbus_message_get_type(call) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    DBusMessage *with = common(call, about_menu, menu_has, sizeof menu_has / sizeof *menu_has, add_menu_value);
    if (with) return answer(bus, call, with);
    const char *what = dbus_message_get_member(call);
    It in, to, list;
    if (!dbus_message_iter_init(call, &in)) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    bool of_one = dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_INT32, of_some = dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_ARRAY;
    int32_t id = 0;
    if (of_one) dbus_message_iter_get_basic(&in, &id);
    if (!of_one && !of_some) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    with = dbus_message_new_method_return(call);
    dbus_message_iter_init_append(with, &to);
    if (!strcmp(what, "GetLayout") && of_one) {
        int32_t deep = -1;
        if (dbus_message_iter_next(&in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_INT32) dbus_message_iter_get_basic(&in, &deep);
        add(&to, DBUS_TYPE_UINT32, &revision);
        add_layout(&to, row_at(id), deep != 0);
    } else if (!strcmp(what, "GetGroupProperties") && of_some) {
        // No ids at all means every row.
        dbus_message_iter_open_container(&to, DBUS_TYPE_ARRAY, "(ia{sv})", &list);
        It ids;
        dbus_message_iter_recurse(&in, &ids);
        bool all = dbus_message_iter_get_arg_type(&ids) == DBUS_TYPE_INVALID;
        for (int i = all ? -1 : 0; all ? i < row_count : dbus_message_iter_get_arg_type(&ids) == DBUS_TYPE_INT32; i++) {
            const Row *r = NULL;
            if (all) r = i < 0 ? NULL : &rows[i], id = r ? r->id : 0;
            else {
                dbus_message_iter_get_basic(&ids, &id);
                dbus_message_iter_next(&ids);
                if (id && !(r = row_at(id))) continue;
            }
            It one;
            dbus_message_iter_open_container(&list, DBUS_TYPE_STRUCT, NULL, &one);
            add(&one, DBUS_TYPE_INT32, &id);
            add_row_values(&one, r);
            dbus_message_iter_close_container(&list, &one);
        }
        dbus_message_iter_close_container(&to, &list);
    } else if (!strcmp(what, "Event") && of_one) {
        const char *event = "";
        if (dbus_message_iter_next(&in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_STRING) dbus_message_iter_get_basic(&in, &event);
        menu_event(id, event);
    } else if (!strcmp(what, "EventGroup") && of_some) {
        It events, one;
        dbus_message_iter_recurse(&in, &events);
        for (; dbus_message_iter_get_arg_type(&events) == DBUS_TYPE_STRUCT; dbus_message_iter_next(&events)) {
            const char *event = "";
            dbus_message_iter_recurse(&events, &one);
            if (dbus_message_iter_get_arg_type(&one) != DBUS_TYPE_INT32) break;
            dbus_message_iter_get_basic(&one, &id);
            if (dbus_message_iter_next(&one) && dbus_message_iter_get_arg_type(&one) == DBUS_TYPE_STRING) dbus_message_iter_get_basic(&one, &event);
            menu_event(id, event);
        }
        dbus_message_iter_open_container(&to, DBUS_TYPE_ARRAY, "i", &list), dbus_message_iter_close_container(&to, &list);
    } else if (!strcmp(what, "AboutToShow")) add(&to, DBUS_TYPE_BOOLEAN, &(dbus_bool_t){ FALSE });
    else if (!strcmp(what, "AboutToShowGroup")) {
        for (int i = 0; i < 2; i++) dbus_message_iter_open_container(&to, DBUS_TYPE_ARRAY, "i", &list), dbus_message_iter_close_container(&to, &list);
    } else {
        dbus_message_unref(with);
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    return answer(bus, call, with);
}

// --- Telling the bar

static void tell(const char *path, const char *interface, const char *what) {
    DBusMessage *signal = there ? dbus_message_new_signal(path, interface, what) : NULL;
    if (!signal) return;
    if (!strcmp(what, "NewStatus")) dbus_message_append_args(signal, DBUS_TYPE_STRING, &(const char *){ shown ? "Active" : "Passive" }, DBUS_TYPE_INVALID);
    if (!strcmp(what, "LayoutUpdated")) dbus_message_append_args(signal, DBUS_TYPE_UINT32, &revision, DBUS_TYPE_INT32, &(int32_t){ 0 }, DBUS_TYPE_INVALID);
    dbus_connection_send(bloodcast_bus(), signal, NULL);
    dbus_message_unref(signal);
}

static void registered(DBusMessage *said, void *unused) {
    (void)unused;
    there = said;
    // The Omakey that this one replaced may go now, and its icon with it: there is another in its place.
    bloodcast_leave_old_bus();
}

static void register_item(void) {
    DBusMessage *call = dbus_message_new_method_call(WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem");
    dbus_message_set_auto_start(call, FALSE);
    dbus_message_append_args(call, DBUS_TYPE_STRING, &(const char *){ ITEM_PATH }, DBUS_TYPE_INVALID);
    bloodcast_ask(bloodcast_bus(), call, 5000, registered, NULL);
}

// The bar may start after us, or anew.
static DBusHandlerResult heard(DBusConnection *bus, DBusMessage *said, void *unused) {
    (void)bus, (void)unused;
    const char *name = "", *before = "", *now = "";
    if (dbus_message_is_signal(said, "org.freedesktop.DBus", "NameOwnerChanged") && dbus_message_get_args(said, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &before, DBUS_TYPE_STRING, &now, DBUS_TYPE_INVALID) && !strcmp(name, WATCHER)) {
        there = false;
        if (*now && shown) register_item();
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

// The desktop said for the first time whether it is dark, or changed it.
void bloodcast_tray_colors(void) {
    if (listens && !there && shown) register_item();
    else if (there && shown && drawn_ink != ink()) tell(ITEM_PATH, ITEM, "NewIcon");
}

// --- What Blood asks for

// Takes the rows of the menu behind the icon: lines of number, key, modifiers and words. An empty one is a separator.
uint64_t bloodcast_set_menus(const uint8_t *app, size_t app_len, const uint8_t *help, size_t help_len, const uint8_t *icon, size_t icon_len) {
    (void)app, (void)app_len, (void)help, (void)help_len;
    char *text = bloodcast_text_of(icon, icon_len);
    if (menu_text && !strcmp(menu_text, text)) return free(text), 1;
    free(menu_text);
    menu_text = text;
    for (int i = 0; i < row_count; i++) free(rows[i].label);
    row_count = 0;
    char *copy = strdup(text), *rest = copy;
    for (char *line; (line = strsep(&rest, "\n")) && row_count < (int)(sizeof rows / sizeof *rows);) {
        if (!*line) {
            // The text ends with a line end.
            if (rest) rows[row_count] = (Row){ .id = 100 + row_count }, row_count++;
            continue;
        }
        char *words[4] = { 0 };
        for (int i = 0; i < 4; i++) words[i] = i < 3 ? strsep(&line, "\t") : line;
        if (!words[3]) continue;
        // An underscore would underline the letter after it.
        Text label = {};
        for (const char *c = words[3]; *c; c++) bloodcast_add(&label, *c == '_' ? "__" : (char[]){ *c, 0 });
        rows[row_count++] = (Row){ (int32_t)atoi(words[0]), (uint32_t)atoi(words[1]), (uint32_t)atoi(words[2]), label.data };
    }
    free(copy);
    revision++;
    tell(MENU_PATH, MENU, "LayoutUpdated");
    return 1;
}

// Shows (1) or hides (0) the icon in the bar, or dims it (2). Returns whether the desktop has a place for it.
uint64_t bloodcast_menu_icon(uint64_t show) {
    DBusConnection *bus = show || shown ? bloodcast_bus() : NULL;
    if (!bus) return 0;
    uint64_t before = shown;
    shown = show;
    if (!listens) {
        listens = true;
        static const DBusObjectPathVTable item = { .message_function = item_asked }, menu = { .message_function = menu_asked };
        dbus_connection_register_object_path(bus, ITEM_PATH, &item, NULL);
        dbus_connection_register_object_path(bus, MENU_PATH, &menu, NULL);
        dbus_bus_add_match(bus, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='" WATCHER "'", NULL);
        dbus_connection_add_filter(bus, heard, NULL, NULL);
        // Else once the desktop has told its colors.
        if (bloodcast_settings_known()) register_item();
    } else if (before != show) {
        if (show && !there) register_item();
        tell(ITEM_PATH, ITEM, "NewIcon"), tell(ITEM_PATH, ITEM, "NewToolTip"), tell(ITEM_PATH, ITEM, "NewStatus");
    }
    return there;
}
