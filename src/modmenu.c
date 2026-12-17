// The mod menu (PLAN.md step 13): a panel on the main menu's left screen with one button per mod, as BSML's menu
// buttons on PC. Other plugins add buttons through custommaps_add_menu_button (custommaps.h).
//
// The panel is a copy of the game's OptionsViewController (a view controller with a canvas, a raycaster and a
// "Wrapper" of three picture tiles): the tiles are hidden and the Wrapper's row becomes a column. The buttons are
// copies of the level detail view's "PracticeButton" (a text button), with their localization component removed so
// they keep our label. Copies (Object.Instantiate) lose what Zenject injected: the raycaster's physics raycaster is
// copied over by hand, and hover hints are removed.
//
// A button calls C through a delegate made by bridge_new_delegate. Everything here runs on the game's main thread
// except custommaps_add_menu_button, which only fills a slot.

#include "modmenu.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "custommaps.h"
#include "levels.h"
#include "log.h"

#define AT(obj, off, type) (*(type *)((uint8_t *)(obj) + (off)))

#define MAX_BUTTONS 16
#define MAX_LABEL   48

// Fields (2.04 dump).
#define MAINFLOW_MAIN_MENU_VC   0xF8  // MainFlowCoordinator._mainMenuViewController
#define MAINFLOW_OPTIONS_VC     0x108 // MainFlowCoordinator._optionsViewController
#define RAYCASTER_PHYSICS       0x30  // VRGraphicRaycaster._physicsRaycaster ([Inject])
#define FLOW_PROVIDED_LEFT      0x80  // FlowCoordinator._providedLeftScreenViewController
#define FLOW_PROVIDED           0xA0  // FlowCoordinator._viewControllersWereProvided
#define ANIMATION_NONE          0     // ViewController.AnimationType.None

// Unity methods with same-arity overloads, by their 2.04 dump address.
#define RVA_OBJECT_SET_NAME          0x02E69920
#define RVA_OBJECT_INSTANTIATE       0x02E6A3D0 // Instantiate(Object)
#define RVA_OBJECT_INSTANTIATE_PARENT 0x02E6A9C0 // Instantiate(Object, Transform)
#define RVA_OBJECT_DESTROY_IMMEDIATE 0x02E6AF30
#define RVA_OBJECT_GET_NAME          0x02E69820
#define RVA_GO_GET_COMPONENT         0x02E5D5C0 // GetComponent(Type)
#define RVA_GO_GET_COMPONENT_CHILD   0x02E62F20 // GetComponentInChildren(Type)
#define RVA_GO_ADD_COMPONENT         0x02E63850
#define RVA_GO_SET_ACTIVE            0x02E63C60
#define RVA_GO_GET_TRANSFORM         0x02E63AB0
#define RVA_COMP_GET_GAMEOBJECT      0x02E5D4E0
#define RVA_TRANSFORM_FIND           0x02E79FB0
#define RVA_RESOURCES_FIND_ALL       0x02E5AED0 // Resources.FindObjectsOfTypeAll(Type)

// --- Registered buttons (any thread) --------------------------------------------------------------------------

typedef struct {
    volatile int ready;
    char label[MAX_LABEL];
    custommaps_menu_fn fn;
    void *context;
} MenuButton;

static MenuButton g_buttons[MAX_BUTTONS];
static volatile int g_reserved; // slots handed out

int custommaps_add_menu_button(const char *label, custommaps_menu_fn fn, void *context)
{
    if (!label || !label[0] || !fn)
        return -1;
    int slot = __atomic_fetch_add(&g_reserved, 1, __ATOMIC_SEQ_CST);
    if (slot >= MAX_BUTTONS) {
        LOG("modmenu: no room for \"%s\" (%d buttons at most)", label, MAX_BUTTONS);
        return -1;
    }
    MenuButton *b = &g_buttons[slot];
    snprintf(b->label, sizeof(b->label), "%s", label);
    b->fn = fn;
    b->context = context;
    __atomic_store_n(&b->ready, 1, __ATOMIC_RELEASE);
    LOG("modmenu: button \"%s\" added", b->label);
    return 0;
}

// Buttons ready to show, in order (a slot still being filled ends the list).
static int ready_buttons(void)
{
    int n = 0;
    while (n < MAX_BUTTONS && n < g_reserved && __atomic_load_n(&g_buttons[n].ready, __ATOMIC_ACQUIRE))
        n++;
    return n;
}

// --- Managed helpers -----------------------------------------------------------------------------------------

static char g_err[1024];

static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **params)
{
    g_err[0] = 0;
    if (!m) {
        LOG("modmenu: %s: method not found", what);
        snprintf(g_err, sizeof(g_err), "method not found");
        return NULL;
    }
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("modmenu: %s threw: %.500s", what, g_err);
    return r;
}

static void set_ref(void *obj, int off, void *value)
{
    void **field = (void **)((uint8_t *)obj + off);
    if (il2cpp.gc_wbarrier_set_field)
        il2cpp.gc_wbarrier_set_field(obj, field, value);
    else
        *field = value;
}

static struct {
    int tried, ok;
    const MethodInfo *set_name, *get_name, *instantiate, *instantiate_parent, *destroy_immediate, *alive, *get_component,
        *get_component_child, *add_component, *set_active, *go_transform, *comp_gameobject, *find, *find_all,
        *set_left, *on_click, *add_listener, *set_text, *set_spacing, *set_alignment, *set_control_w, *set_control_h,
        *set_expand_w, *set_expand_h, *set_interactable;
    Il2CppClass *button_class, *action_class;
    Il2CppObject *t_button, *t_view_controller, *t_raycaster, *t_horizontal, *t_vertical, *t_text, *t_localized,
        *t_hover, *t_localized_hover;
} U;

static const MethodInfo *by_rva(const char *ns, const char *klass, uint32_t rva)
{
    return bridge_find_method_rva(NULL, ns, klass, rva);
}

static const MethodInfo *by_name(const char *ns, const char *klass, const char *method, int argc)
{
    const MethodInfo *m = bridge_find_method(NULL, ns, klass, method, argc);
    if (!m)
        LOG("modmenu: %s.%s::%s/%d not found", ns, klass, method, argc);
    return m;
}

static Il2CppObject *type_of(const char *ns, const char *klass)
{
    Il2CppClass *k = bridge_find_class(NULL, ns, klass);
    if (!k)
        LOG("modmenu: class %s.%s not found", ns, klass);
    return bridge_type_object(k);
}

static int resolve(void)
{
    if (U.tried)
        return U.ok;
    U.tried = 1;
    U.set_name = by_rva("UnityEngine", "Object", RVA_OBJECT_SET_NAME);
    U.get_name = by_rva("UnityEngine", "Object", RVA_OBJECT_GET_NAME);
    U.instantiate = by_rva("UnityEngine", "Object", RVA_OBJECT_INSTANTIATE);
    U.instantiate_parent = by_rva("UnityEngine", "Object", RVA_OBJECT_INSTANTIATE_PARENT);
    U.destroy_immediate = by_rva("UnityEngine", "Object", RVA_OBJECT_DESTROY_IMMEDIATE);
    U.alive = by_name("UnityEngine", "Object", "op_Implicit", 1);
    U.get_component = by_rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENT);
    U.get_component_child = by_rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENT_CHILD);
    U.add_component = by_rva("UnityEngine", "GameObject", RVA_GO_ADD_COMPONENT);
    U.set_active = by_rva("UnityEngine", "GameObject", RVA_GO_SET_ACTIVE);
    U.go_transform = by_rva("UnityEngine", "GameObject", RVA_GO_GET_TRANSFORM);
    U.comp_gameobject = by_rva("UnityEngine", "Component", RVA_COMP_GET_GAMEOBJECT);
    U.find = by_rva("UnityEngine", "Transform", RVA_TRANSFORM_FIND);
    U.find_all = by_rva("UnityEngine", "Resources", RVA_RESOURCES_FIND_ALL);
    U.set_left = by_name("HMUI", "FlowCoordinator", "SetLeftScreenViewController", 2);
    U.on_click = by_name("UnityEngine.UI", "Button", "get_onClick", 0);
    U.add_listener = by_name("UnityEngine.Events", "UnityEvent", "AddListener", 1);
    U.set_text = by_name("TMPro", "TMP_Text", "set_text", 1);
    U.set_spacing = by_name("UnityEngine.UI", "HorizontalOrVerticalLayoutGroup", "set_spacing", 1);
    U.set_control_w = by_name("UnityEngine.UI", "HorizontalOrVerticalLayoutGroup", "set_childControlWidth", 1);
    U.set_control_h = by_name("UnityEngine.UI", "HorizontalOrVerticalLayoutGroup", "set_childControlHeight", 1);
    U.set_expand_w = by_name("UnityEngine.UI", "HorizontalOrVerticalLayoutGroup", "set_childForceExpandWidth", 1);
    U.set_expand_h = by_name("UnityEngine.UI", "HorizontalOrVerticalLayoutGroup", "set_childForceExpandHeight", 1);
    U.set_alignment = by_name("UnityEngine.UI", "LayoutGroup", "set_childAlignment", 1);
    U.set_interactable = by_name("UnityEngine.UI", "Selectable", "set_interactable", 1);
    U.button_class = bridge_find_class(NULL, "UnityEngine.UI", "Button");
    U.action_class = bridge_find_class(NULL, "UnityEngine.Events", "UnityAction");
    U.t_button = bridge_type_object(U.button_class);
    U.t_view_controller = type_of("HMUI", "ViewController");
    U.t_raycaster = type_of("VRUIControls", "VRGraphicRaycaster");
    U.t_horizontal = type_of("UnityEngine.UI", "HorizontalLayoutGroup");
    U.t_vertical = type_of("UnityEngine.UI", "VerticalLayoutGroup");
    U.t_text = type_of("TMPro", "TMP_Text");
    U.t_localized = type_of("BGLib.Polyglot", "LocalizedTextMeshProUGUI");
    U.t_hover = type_of("HMUI", "HoverHint");
    U.t_localized_hover = type_of("", "LocalizedHoverHint");
    U.ok = U.set_name && U.get_name && U.instantiate && U.instantiate_parent && U.destroy_immediate && U.alive &&
           U.get_component && U.get_component_child && U.add_component && U.set_active && U.go_transform &&
           U.comp_gameobject && U.find && U.find_all && U.set_left && U.on_click && U.add_listener && U.set_text &&
           U.set_spacing && U.set_control_w && U.set_control_h && U.set_expand_w && U.set_expand_h &&
           U.set_alignment && U.set_interactable && U.action_class && U.t_button && U.t_view_controller &&
           U.t_raycaster && U.t_horizontal && U.t_vertical && U.t_text;
    LOG("modmenu: game methods %s", U.ok ? "found" : "missing: no mod menu");
    return U.ok;
}

static int alive(void *unity_object)
{
    if (!unity_object)
        return 0;
    void *args[1] = {unity_object};
    Il2CppObject *r = call("Object.op_Implicit", U.alive, NULL, args);
    return r && *(uint8_t *)il2cpp.object_unbox(r);
}

static void *game_object(void *component) { return call("Component.get_gameObject", U.comp_gameobject, component, NULL); }

static void *transform_of(void *go) { return call("GameObject.get_transform", U.go_transform, go, NULL); }

static void *component(void *go, Il2CppObject *type, int in_children)
{
    void *args[1] = {type};
    return type ? call("GameObject.GetComponent", in_children ? U.get_component_child : U.get_component, go, args) : NULL;
}

static void destroy_component(void *go, Il2CppObject *type)
{
    void *c;
    while ((c = component(go, type, 1)) != NULL) {
        void *args[1] = {c};
        call("Object.DestroyImmediate", U.destroy_immediate, NULL, args);
        if (g_err[0])
            return;
    }
}

static void set_name(void *unity_object, const char *name)
{
    void *args[1] = {il2cpp.string_new(name)};
    call("Object.set_name", U.set_name, unity_object, args);
}

static void set_active(void *go, int active)
{
    uint8_t value = active ? 1 : 0;
    void *args[1] = {&value};
    call("GameObject.SetActive", U.set_active, go, args);
}

static void set_bool(const char *what, const MethodInfo *m, void *obj, int value)
{
    uint8_t v = value ? 1 : 0;
    void *args[1] = {&v};
    call(what, m, obj, args);
}

// --- The panel -----------------------------------------------------------------------------------------------

static void *g_main_flow;    // the MainFlowCoordinator last seen (it lives as long as the menu scene)
static void *g_panel;        // the panel's ViewController (rooted by g_panel_handle)
static uint32_t g_panel_handle;
static int g_panel_buttons;  // buttons in the panel when it was built
static int g_build_failed;

static void on_button(void *context, const MethodInfo *method)
{
    int index = (int)(intptr_t)context - 1;
    if (index < 0 || index >= MAX_BUTTONS || !g_buttons[index].ready)
        return;
    LOG("modmenu: \"%s\" pressed", g_buttons[index].label);
    g_buttons[index].fn(g_buttons[index].context);
}

// The level detail view's Practice button, the template for the panel's buttons. The menu scene holds it from the
// start (inactive until Solo opens), like BSML finds it on PC.
static void *find_practice_button(void)
{
    void *args[1] = {U.t_button};
    Il2CppArray *all = (Il2CppArray *)call("Resources.FindObjectsOfTypeAll", U.find_all, NULL, args);
    uintptr_t n = all ? il2cpp.array_length(all) : 0;
    void *found = NULL;
    for (uintptr_t i = 0; i < n; i++) {
        void *b = bridge_array_data(all)[i];
        char name[64];
        Il2CppString *s = (Il2CppString *)call("Object.get_name", U.get_name, b, NULL);
        if (strcmp(bridge_string_utf8(s, name, sizeof(name)), "PracticeButton") == 0)
            found = b;
    }
    return found;
}

static void *add_button(void *template_button, void *parent, int index)
{
    void *args[2] = {game_object(template_button), parent};
    void *go = call("Object.Instantiate", U.instantiate_parent, NULL, args);
    if (!go)
        return NULL;
    char name[32];
    snprintf(name, sizeof(name), "ModMenuButton%d", index);
    set_name(go, name);
    destroy_component(go, U.t_localized);
    destroy_component(go, U.t_localized_hover);
    destroy_component(go, U.t_hover);
    void *text = component(go, U.t_text, 1);
    if (text) {
        void *targs[1] = {il2cpp.string_new(g_buttons[index].label)};
        call("TMP_Text.set_text", U.set_text, text, targs);
    }
    void *button = component(go, U.t_button, 0);
    if (!button)
        return NULL;
    set_bool("Selectable.set_interactable", U.set_interactable, button, 1);
    void *event = call("Button.get_onClick", U.on_click, button, NULL);
    Il2CppObject *action = bridge_new_delegate(U.action_class, (void *)on_button, (void *)(intptr_t)(index + 1));
    if (!event || !action)
        return NULL;
    void *largs[1] = {action};
    call("UnityEvent.AddListener", U.add_listener, event, largs);
    set_active(go, 1);
    return g_err[0] ? NULL : go;
}

static void drop_panel(void)
{
    if (g_panel_handle) {
        if (alive(g_panel)) {
            void *args[1] = {game_object(g_panel)};
            call("Object.DestroyImmediate", U.destroy_immediate, NULL, args);
        }
        il2cpp.gchandle_free(g_panel_handle);
    }
    g_panel = NULL;
    g_panel_handle = 0;
    g_panel_buttons = 0;
}

static void *build_panel(void *main_flow, int buttons)
{
    void *options = AT(main_flow, MAINFLOW_OPTIONS_VC, void *);
    void *practice = find_practice_button();
    if (!options || !practice) {
        LOG("modmenu: can't build the panel: %s missing", options ? "PracticeButton" : "OptionsViewController");
        return NULL;
    }
    void *args[1] = {game_object(options)};
    void *go = call("Object.Instantiate", U.instantiate, NULL, args);
    if (!go)
        return NULL;
    set_name(go, "CustomMapsModMenu");
    void *vc = component(go, U.t_view_controller, 0);
    g_panel = vc;
    g_panel_handle = il2cpp.gchandle_new((Il2CppObject *)vc, false);
    g_panel_buttons = buttons;

    // Raycasts need what Zenject injected into the original.
    void *raycaster = component(go, U.t_raycaster, 0);
    void *template_raycaster = component(game_object(options), U.t_raycaster, 0);
    if (raycaster && template_raycaster)
        set_ref(raycaster, RAYCASTER_PHYSICS, AT(template_raycaster, RAYCASTER_PHYSICS, void *));

    // The Wrapper's row of tiles becomes a column of text buttons.
    void *fargs[1] = {il2cpp.string_new("Wrapper")};
    void *wrapper = call("Transform.Find", U.find, transform_of(go), fargs);
    if (!vc || !wrapper) {
        LOG("modmenu: the Options view has changed (no ViewController or Wrapper)");
        drop_panel();
        return NULL;
    }
    void *wrapper_go = game_object(wrapper);
    static const char *tiles[] = {"EditAvatarButton", "PlayerOptionsButton", "SettingsButton"};
    for (int i = 0; i < 3; i++) {
        void *targs[1] = {il2cpp.string_new(tiles[i])};
        void *tile = call("Transform.Find", U.find, wrapper, targs);
        if (tile)
            set_active(game_object(tile), 0);
    }
    destroy_component(wrapper_go, U.t_horizontal);
    void *cargs[1] = {U.t_vertical};
    void *column = call("GameObject.AddComponent", U.add_component, wrapper_go, cargs);
    if (column) {
        float spacing = 1.5f;
        void *sargs[1] = {&spacing};
        call("set_spacing", U.set_spacing, column, sargs);
        int32_t upper_center = 1; // TextAnchor.UpperCenter
        void *aargs[1] = {&upper_center};
        call("set_childAlignment", U.set_alignment, column, aargs);
        set_bool("set_childControlWidth", U.set_control_w, column, 0);
        set_bool("set_childControlHeight", U.set_control_h, column, 0);
        set_bool("set_childForceExpandWidth", U.set_expand_w, column, 0);
        set_bool("set_childForceExpandHeight", U.set_expand_h, column, 0);
    }
    int added = 0;
    for (int i = 0; i < buttons; i++)
        added += add_button(practice, wrapper, i) != NULL;
    LOG("modmenu: panel built with %d of %d buttons", added, buttons);
    return vc;
}

// Shows the panel on the main menu's left screen (call after the main menu became the top view). `provide`: the
// flow coordinator is in a DidActivate that added it to the hierarchy; its caller then presents the views recorded by
// ProvideInitialViewControllers and would replace a left view set now, so the panel is recorded instead.
static void show_panel(void *main_flow, int32_t animation, int provide)
{
    int buttons = ready_buttons();
    if (!buttons || g_build_failed > 3 || !resolve())
        return;
    g_main_flow = main_flow;
    if (g_panel && (!alive(g_panel) || g_panel_buttons != buttons))
        drop_panel(); // the menu scene was reloaded, or buttons were added since
    if (!g_panel && !build_panel(main_flow, buttons)) {
        g_build_failed++;
        return;
    }
    if (provide) {
        set_ref(main_flow, FLOW_PROVIDED_LEFT, g_panel);
        return;
    }
    void *args[2] = {g_panel, &animation};
    call("FlowCoordinator.SetLeftScreenViewController", U.set_left, main_flow, args);
}

// --- Hooks ---------------------------------------------------------------------------------------------------

typedef void (*top_will_change_fn)(void *self, void *old_vc, void *new_vc, int32_t animation, const MethodInfo *mi);
typedef void (*did_activate_fn)(void *self, uint8_t first, uint8_t added, uint8_t screen_system, const MethodInfo *mi);
static top_will_change_fn orig_top_will_change;
static did_activate_fn orig_did_activate;

// Back to the main menu from Options, Help and the like.
static void hook_top_will_change(void *self, void *old_vc, void *new_vc, int32_t animation, const MethodInfo *mi)
{
    orig_top_will_change(self, old_vc, new_vc, animation, mi);
    if (new_vc && new_vc == AT(self, MAINFLOW_MAIN_MENU_VC, void *))
        show_panel(self, animation, 0);
}

// The main menu's first appearance, and its return from Solo, Party and the like.
static void hook_did_activate(void *self, uint8_t first, uint8_t added, uint8_t screen_system, const MethodInfo *mi)
{
    orig_did_activate(self, first, added, screen_system, mi);
    show_panel(self, ANIMATION_NONE, added && AT(self, FLOW_PROVIDED, uint8_t));
}

void *custommaps_menu_flow_coordinator(void) { return g_main_flow && alive(g_main_flow) ? g_main_flow : NULL; }

static void reload_songs(void *context)
{
    (void)context;
    custommaps_request_reload(); // the same path as other plugins
}

static int hook(const char *klass, const char *method, int argc, void *replacement, void **orig)
{
    uintptr_t addr = bridge_method_addr(NULL, "", klass, method, argc);
    char name[96];
    snprintf(name, sizeof(name), "%s::%s", klass, method);
    return addr && hook_install(name, addr, replacement, orig) ? 0 : 1;
}

int modmenu_install_hooks(void)
{
    custommaps_add_menu_button("Reload songs", reload_songs, NULL);
    return hook("MainFlowCoordinator", "TopViewControllerWillChange", 3, (void *)hook_top_will_change,
                (void **)&orig_top_will_change) +
           hook("MainFlowCoordinator", "DidActivate", 3, (void *)hook_did_activate, (void **)&orig_did_activate);
}

