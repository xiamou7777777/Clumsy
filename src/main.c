#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <winsock2.h>
#include <Windows.h>
#include "iup.h"
#include "common.h"
#include "process_filter.h"
#include "process_picker.h"

// ! the order decides which module get processed first
Module* modules[MODULE_CNT] = {
    &lagModule,
    &dropModule,
    &throttleModule,
    &dupModule,
    &oodModule,
    &tamperModule,
    &resetModule,
	&bandwidthModule,
};

volatile short sendState = SEND_STATUS_NONE;

// global iup handlers
static Ihandle *dialog, *topFrame, *bottomFrame; 
static Ihandle *statusLabel;
static Ihandle *filterText, *filterButton;
Ihandle *filterSelectList;
static Ihandle *processSummary, *chooseProcessButton, *manualModeButton;
static ProcessEntry selectedProcess;
static BOOL filtering;
static DWORD processPid;
static HANDLE processTarget;
static char *manualFilter;
static int manualPreset;

static const char *manualNotice =
    "NOTICE: When capturing localhost (loopback) packets, you CAN'T include inbound criteria.\n"
    "Filters like 'udp' need to be 'udp and outbound' to work. See readme for more info.";
// timer to update icons
static Ihandle *stateIcon;
static Ihandle *timer;
static Ihandle *timeout = NULL;

void showStatus(const char *line);
static int uiOnDialogShow(Ihandle *ih, int state);
static int uiStopCb(Ihandle *ih);
static int uiStartCb(Ihandle *ih);
static int uiTimerCb(Ihandle *ih);
static int uiTimeoutCb(Ihandle *ih);
static int uiListSelectCb(Ihandle *ih, char *text, int item, int state);
static int uiFilterTextCb(Ihandle *ih);
static int uiChooseProcessCb(Ihandle *ih);
static int uiManualModeCb(Ihandle *ih);
static BOOL pollActiveProcessFilter(void);
static void uiSetupModule(Module *module, Ihandle *parent);

// serializing config files using a stupid custom format
#define CONFIG_FILE "config.txt"
#define CONFIG_MAX_RECORDS 64
#define CONFIG_BUF_SIZE 4096
typedef struct {
    char* filterName;
    char* filterValue;
} filterRecord;
UINT filtersSize;
filterRecord filters[CONFIG_MAX_RECORDS] = {0};
char configBuf[CONFIG_BUF_SIZE+2]; // add some padding to write \n
BOOL parameterized = 0; // parameterized flag, means reading args from command line

// loading up filters and fill in
void loadConfig() {
    char path[MSG_BUFSIZE];
    char *p;
    FILE *f;
    GetModuleFileName(NULL, path, MSG_BUFSIZE);
    LOG("Executable path: %s", path);
    p = strrchr(path, '\\');
    if (p == NULL) p = strrchr(path, '/'); // holy shit
    strcpy(p+1, CONFIG_FILE);
    LOG("Config path: %s", path);
    f = fopen(path, "r");
    if (f) {
        size_t len;
        char *current, *last;
        len = fread(configBuf, sizeof(char), CONFIG_BUF_SIZE, f);
        if (len == CONFIG_BUF_SIZE) {
            LOG("Config file is larger than %d bytes, get truncated.", CONFIG_BUF_SIZE);
        }
        // always patch in a newline at the end to ease parsing
        configBuf[len] = '\n';
        configBuf[len+1] = '\0';

        // parse out the kv pairs. isn't quite safe
        filtersSize = 0;
        last = current = configBuf;
        do {
            // eat up empty lines
EAT_SPACE:  while (isspace(*current)) { ++current; }
            if (*current == '#') {
                current = strchr(current, '\n');
                if (!current) break;
                current = current + 1;
                goto EAT_SPACE;
            }

            // now we can start
            last = current;
            current = strchr(last, ':');
            if (!current) break;
            *current = '\0';
            filters[filtersSize].filterName = last;
            current += 1;
            while (isspace(*current)) { ++current; } // eat potential space after :
            last = current;
            current = strchr(last, '\n');
            if (!current) break;
            filters[filtersSize].filterValue = last;
            *current = '\0';
            if (*(current-1) == '\r') *(current-1) = 0;
            last = current = current + 1;
            ++filtersSize;
        } while (last && last - configBuf < CONFIG_BUF_SIZE);
        LOG("Loaded %u records.", filtersSize);
    }

    if (!f || filtersSize == 0)
    {
        LOG("Failed to load from config. Fill in a simple one.");
        // config is missing or ill-formed. fill in some simple ones
        filters[filtersSize].filterName = "loopback packets";
        filters[filtersSize].filterValue = "outbound and ip.DstAddr >= 127.0.0.1 and ip.DstAddr <= 127.255.255.255";
        filtersSize = 1;
    }
}

void init(int argc, char* argv[]) {
    UINT ix;
    Ihandle *topVbox, *bottomVbox, *dialogVBox, *controlHbox, *processHbox;
    Ihandle *noneIcon, *doingIcon, *errorIcon;
    char* arg_value = NULL;

    // fill in config
    loadConfig();

    // iup inits
    IupOpen(&argc, &argv);
    IupSetGlobal("UTF8MODE", "YES");

    // this is so easy to get wrong so it's pretty worth noting in the program
    statusLabel = IupLabel(manualNotice);
    IupSetAttribute(statusLabel, "EXPAND", "HORIZONTAL");
    IupSetAttribute(statusLabel, "PADDING", "8x8");

    topFrame = IupFrame(
        topVbox = IupVbox(
            processHbox = IupHbox(
                chooseProcessButton = IupButton("Choose process...", NULL),
                processSummary = IupLabel("Manual filter active"),
                manualModeButton = IupButton("Manual filter", NULL),
                NULL
            ),
            filterText = IupText(NULL),
            controlHbox = IupHbox(
                stateIcon = IupLabel(NULL),
                filterButton = IupButton("Start", NULL),
                IupFill(),
                IupLabel("Presets:  "),
                filterSelectList = IupList(NULL),
                NULL
            ),
            NULL
        )
    );

    // parse arguments and set globals *before* setting up UI.
    // arguments can be read and set after callbacks are setup
    // FIXME as Release is built as WindowedApp, stdout/stderr won't show
    LOG("argc: %d", argc);
    if (argc > 1) {
        if (!parseArgs(argc, argv)) {
            fprintf(stderr, "invalid argument count. ensure you're using options as \"--drop on\"");
            exit(-1); // fail fast.
        }
        parameterized = 1;
    }

    IupSetAttribute(topFrame, "TITLE", "Filtering");
    IupSetAttribute(topFrame, "EXPAND", "HORIZONTAL");
    IupSetAttribute(processHbox, "ALIGNMENT", "ACENTER");
    IupSetAttribute(processHbox, "GAP", "6");
    IupSetAttribute(processSummary, "EXPAND", "HORIZONTAL");
    IupSetAttribute(processSummary, "ELLIPSIS", "YES");
    IupSetAttribute(chooseProcessButton, "PADDING", "8x");
    IupSetAttribute(manualModeButton, "PADDING", "8x");
    IupSetAttribute(manualModeButton, "ACTIVE", "NO");
    IupSetAttribute(chooseProcessButton, "TIP", "Search running apps and background processes by name or PID.");
    IupSetAttribute(manualModeButton, "TIP", "Clear the process target and restore the manual filter.");
    IupSetCallback(chooseProcessButton, "ACTION", uiChooseProcessCb);
    IupSetCallback(manualModeButton, "ACTION", uiManualModeCb);
    IupSetAttribute(filterText, "EXPAND", "HORIZONTAL");
    IupSetCallback(filterText, "VALUECHANGED_CB", (Icallback)uiFilterTextCb);
    IupSetAttribute(filterButton, "PADDING", "8x");
    IupSetCallback(filterButton, "ACTION", uiStartCb);
    IupSetAttribute(topVbox, "NCMARGIN", "4x4");
    IupSetAttribute(topVbox, "NCGAP", "4x2");
    IupSetAttribute(controlHbox, "ALIGNMENT", "ACENTER");

    // setup state icon
    IupSetAttribute(stateIcon, "IMAGE", "none_icon");
    IupSetAttribute(stateIcon, "PADDING", "4x");

    // fill in options and setup callback
    IupSetAttribute(filterSelectList, "VISIBLECOLUMNS", "24");
    IupSetAttribute(filterSelectList, "DROPDOWN", "YES");
    for (ix = 0; ix < filtersSize; ++ix) {
        char ixBuf[4];
        sprintf(ixBuf, "%d", ix+1); // ! staring from 1, following lua indexing
        IupStoreAttribute(filterSelectList, ixBuf, filters[ix].filterName);
    }
    IupSetAttribute(filterSelectList, "VALUE", "1");
    IupSetCallback(filterSelectList, "ACTION", (Icallback)uiListSelectCb);
    // set filter text value since the callback won't take effect before main loop starts
    IupSetAttribute(filterText, "VALUE", filters[0].filterValue);

    // functionalities frame 
    bottomFrame = IupFrame(
        bottomVbox = IupVbox(
            NULL
        )
    );
    IupSetAttribute(bottomFrame, "TITLE", "Functions");
    IupSetAttribute(bottomVbox, "NCMARGIN", "4x4");
    IupSetAttribute(bottomVbox, "NCGAP", "4x2");

    // create icons
    noneIcon = IupImage(8, 8, icon8x8);
    doingIcon = IupImage(8, 8, icon8x8);
    errorIcon = IupImage(8, 8, icon8x8);
    IupSetAttribute(noneIcon, "0", "BGCOLOR");
    IupSetAttribute(noneIcon, "1", "224 224 224");
    IupSetAttribute(doingIcon, "0", "BGCOLOR");
    IupSetAttribute(doingIcon, "1", "109 170 44");
    IupSetAttribute(errorIcon, "0", "BGCOLOR");
    IupSetAttribute(errorIcon, "1", "208 70 72");
    IupSetHandle("none_icon", noneIcon);
    IupSetHandle("doing_icon", doingIcon);
    IupSetHandle("error_icon", errorIcon);

    // setup module uis
    for (ix = 0; ix < MODULE_CNT; ++ix) {
        uiSetupModule(*(modules+ix), bottomVbox);
    }

    // dialog
    dialog = IupDialog(
        dialogVBox = IupVbox(
            topFrame,
            bottomFrame,
            statusLabel,
            NULL
        )
    );

    IupSetAttribute(dialog, "TITLE", "clumsy " CLUMSY_VERSION " - Process Picker");
    IupSetAttribute(dialog, "SIZE", "480x"); // add padding manually to width
    IupSetAttribute(dialog, "RESIZE", "NO");
    IupSetCallback(dialog, "SHOW_CB", (Icallback)uiOnDialogShow);


    // global layout settings to affect childrens
    IupSetAttribute(dialogVBox, "ALIGNMENT", "ACENTER");
    IupSetAttribute(dialogVBox, "NCMARGIN", "4x4");
    IupSetAttribute(dialogVBox, "NCGAP", "4x2");

    // setup timer
    timer = IupTimer();
    IupSetAttribute(timer, "TIME", STR(ICON_UPDATE_MS));
    IupSetCallback(timer, "ACTION_CB", uiTimerCb);

    // setup timeout of program
    arg_value = IupGetGlobal("timeout");
    if(arg_value != NULL)
    {
        char valueBuf[16];
        sprintf(valueBuf, "%s000", arg_value);  // convert from seconds to milliseconds

        timeout = IupTimer();
        IupStoreAttribute(timeout, "TIME", valueBuf);
        IupSetCallback(timeout, "ACTION_CB", uiTimeoutCb);
        IupSetAttribute(timeout, "RUN", "YES");
    }
}

void startup() {
    // initialize seed
    srand((unsigned int)time(NULL));

    // kickoff event loops
    IupShowXY(dialog, IUP_CENTER, IUP_CENTER);
    IupMainLoop();
    // ! main loop won't return until program exit
}

void cleanup() {
    IupDestroy(timer);
    if (timeout) {
        IupDestroy(timeout);
    }
    if (filtering) divertStop();
    if (processTarget) CloseHandle(processTarget);
    free(manualFilter);

    IupClose();
    endTimePeriod(); // try close if not closing
}

// ui logics
void showStatus(const char *line) {
    const char *current = IupGetAttribute(statusLabel, "TITLE");
    if (!current || strcmp(current, line) != 0)
        IupSetStrAttribute(statusLabel, "TITLE", line);
}

static BOOL processTargetIsAlive(void) {
    return processTarget && WaitForSingleObject(processTarget, 0) == WAIT_TIMEOUT;
}

static void showProcessFilter(const char *value) {
    const char *current = IupGetAttribute(filterText, "VALUE");
    if (!current || strcmp(current, value) != 0)
        IupSetStrAttribute(filterText, "VALUE", value);
}

static void updateFilterControls(void) {
    IupSetAttribute(chooseProcessButton, "ACTIVE", filtering ? "NO" : "YES");
    IupSetAttribute(manualModeButton, "ACTIVE", filtering || !processPid ? "NO" : "YES");
    IupSetAttribute(filterSelectList, "ACTIVE", filtering || processPid ? "NO" : "YES");
    IupSetAttribute(filterText, "ACTIVE", filtering && !processPid ? "NO" : "YES");
    IupSetAttribute(filterText, "READONLY", processPid ? "YES" : "NO");
    IupSetAttribute(filterButton, "ACTIVE", !filtering && processPid && !processTargetIsAlive() ? "NO" : "YES");
}

static void updateProcessSummary(void) {
    char exe[MAX_PATH * 4], label[MAX_PATH * 4 + 64];
    if (!processPid) {
        IupSetAttribute(processSummary, "TITLE", "Manual filter active");
        IupSetAttribute(processSummary, "TIP", NULL);
        return;
    }
    if (!WideCharToMultiByte(CP_UTF8, 0, selectedProcess.name, -1, exe, sizeof(exe), NULL, NULL))
        strcpy(exe, "(process)");
    snprintf(label, sizeof(label), "%s (PID %lu)%s", exe, processPid,
        processTargetIsAlive() ? "" : " - exited");
    IupSetStrAttribute(processSummary, "TITLE", label);
    IupSetStrAttribute(processSummary, "TIP", label);
}

static void showProcessStatus(BOOL running, unsigned endpointCount) {
    char message[MSG_BUFSIZE];
    if (endpointCount) {
        snprintf(message, sizeof(message), "PID %lu: %u filter entries. %s", processPid,
            endpointCount, running ? "Weak-network effects apply to matching packets." :
            "Click Start and enable an effect below.");
    } else {
        snprintf(message, sizeof(message), "PID %lu: no eligible connections. %s", processPid,
            running ? "Watching for connections." : "Start to watch for connections.");
    }
    showStatus(message);
}

static void previewProcessFilter(void) {
    char *value;
    unsigned endpointCount = 0;
    updateProcessSummary();
    if (!processTargetIsAlive()) {
        showProcessFilter("false");
        showStatus("Target unavailable. Choose a running process.");
        return;
    }
    value = processFilterBuild(processPid, &endpointCount);
    if (!value) {
        showProcessFilter("false");
        showStatus("Cannot read target connections. No traffic will be affected.");
        return;
    }
    if (processTargetIsAlive()) {
        showProcessFilter(value);
        showProcessStatus(FALSE, endpointCount);
    } else {
        showProcessFilter("false");
        updateProcessSummary();
        showStatus("Target exited. Choose a running process.");
    }
    free(value);
}

static int uiChooseProcessCb(Ihandle *ih) {
    ProcessEntry entry;
    HANDLE target;
    UNREFERENCED_PARAMETER(ih);
    if (filtering) return IUP_DEFAULT;
    if (!processPickerChoose((HWND)IupGetAttribute(dialog, "HWND"), processPid ? &selectedProcess : NULL, &entry)) {
        if (processPid && !processTargetIsAlive()) previewProcessFilter();
        updateFilterControls();
        return IUP_DEFAULT;
    }

    target = processEntryOpen(&entry);
    if (!target) {
        if (processPid && !processTargetIsAlive()) previewProcessFilter();
        updateFilterControls();
        showStatus("That process exited or could not be opened. The target was not changed.");
        return IUP_DEFAULT;
    }
    if (!processPid) {
        const char *value = IupGetAttribute(filterText, "VALUE");
        if (!value) value = "";
        manualFilter = malloc(strlen(value) + 1);
        if (!manualFilter) {
            CloseHandle(target);
            showStatus("Not enough memory to select a process.");
            return IUP_DEFAULT;
        }
        strcpy(manualFilter, value);
        manualPreset = IupGetInt(filterSelectList, "VALUE");
    }
    if (processTarget) CloseHandle(processTarget);
    selectedProcess = entry;
    processPid = entry.pid;
    processTarget = target;
    previewProcessFilter();
    updateFilterControls();
    return IUP_DEFAULT;
}

static int uiManualModeCb(Ihandle *ih) {
    UNREFERENCED_PARAMETER(ih);
    if (filtering || !processPid) return IUP_DEFAULT;
    if (processTarget) CloseHandle(processTarget);
    processTarget = NULL;
    processPid = 0;
    if (manualFilter) {
        IupSetStrAttribute(filterText, "VALUE", manualFilter);
        IupSetInt(filterSelectList, "VALUE", manualPreset);
        free(manualFilter);
        manualFilter = NULL;
    }
    updateProcessSummary();
    updateFilterControls();
    showStatus(manualNotice);
    return IUP_DEFAULT;
}

// in fact only 32bit binary would run on 64 bit os
// if this happens pop out message box and exit
static BOOL check32RunningOn64(HWND hWnd) {
    BOOL is64ret;
    // consider IsWow64Process return value
    if (IsWow64Process(GetCurrentProcess(), &is64ret) && is64ret) {
        MessageBox(hWnd, (LPCSTR)"You're running 32bit clumsy on 64bit Windows, which wouldn't work. Please use the 64bit clumsy version.",
            (LPCSTR)"Aborting", MB_OK);
        return TRUE;
    }
    return FALSE;
}

static BOOL checkIsRunning() {
    //It will be closed and destroyed when programm terminates (according to MSDN).
    HANDLE hStartEvent = CreateEventW(NULL, FALSE, FALSE, L"Global\\CLUMSY_IS_RUNNING_EVENT_NAME");

    if (hStartEvent == NULL)
        return TRUE;

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hStartEvent);
        hStartEvent = NULL;
        return TRUE;
    }

    return FALSE;
}


static int uiOnDialogShow(Ihandle *ih, int state) {
    // only need to process on show
    HWND hWnd;
    BOOL exit;
    HICON icon;
    HINSTANCE hInstance;
    if (state != IUP_SHOW) return IUP_DEFAULT;
    hWnd = (HWND)IupGetAttribute(ih, "HWND");
    hInstance = GetModuleHandle(NULL);

    // set application icon
    icon = LoadIcon(hInstance, "CLUMSY_ICON");
    SendMessage(hWnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SendMessage(hWnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);

    exit = checkIsRunning();
    if (exit) {
        MessageBox(hWnd, (LPCSTR)"Theres' already an instance of clumsy running.",
            (LPCSTR)"Aborting", MB_OK);
        return IUP_CLOSE;
    }

#ifdef _WIN32
    exit = check32RunningOn64(hWnd);
    if (exit) {
        return IUP_CLOSE;
    }
#endif

    // try elevate and decides whether to exit
    exit = tryElevate(hWnd, parameterized);

    if (!exit && parameterized) {
        setFromParameter(filterText, "VALUE", "filter");
        LOG("is parameterized, start filtering upon execution.");
        uiStartCb(filterButton);
    }

    return exit ? IUP_CLOSE : IUP_DEFAULT;
}

static int uiStartCb(Ihandle *ih) {
    char buf[MSG_BUFSIZE];
    int started;
    UNREFERENCED_PARAMETER(ih);
    if (filtering) return IUP_DEFAULT;
    if (processPid) {
        if (!processTargetIsAlive()) {
            previewProcessFilter();
            updateFilterControls();
            return IUP_DEFAULT;
        }
        started = divertStartProcess(processPid, processTarget, buf);
    } else {
        started = divertStart(IupGetAttribute(filterText, "VALUE"), buf);
    }
    if (!started) {
        showStatus(buf);
        return IUP_DEFAULT;
    }

    filtering = TRUE;
    updateFilterControls();
    IupSetAttribute(filterButton, "TITLE", "Stop");
    IupSetCallback(filterButton, "ACTION", uiStopCb);
    IupSetAttribute(timer, "RUN", "YES");
    if (processPid) pollActiveProcessFilter();
    else showStatus("Started filtering. Enable functionalities to take effect.");

    return IUP_DEFAULT;
}

static int uiStopCb(Ihandle *ih) {
    int ix;
    UNREFERENCED_PARAMETER(ih);
    if (!filtering) return IUP_DEFAULT;

    // try stopping
    IupSetAttribute(filterButton, "ACTIVE", "NO");
    IupSetAttribute(timer, "RUN", "NO");
    divertStop();
    filtering = FALSE;

    IupSetAttribute(filterButton, "TITLE", "Start");
    IupSetCallback(filterButton, "ACTION", uiStartCb);
    updateFilterControls();

    // stop timer and clean up icons
    for (ix = 0; ix < MODULE_CNT; ++ix) {
        modules[ix]->processTriggered = 0; // use = here since is threads already stopped
        IupSetAttribute(modules[ix]->iconHandle, "IMAGE", "none_icon");
    }
    sendState = SEND_STATUS_NONE;
    IupSetAttribute(stateIcon, "IMAGE", "none_icon");

    if (processPid) previewProcessFilter();
    else showStatus("Stopped. To begin again, edit criteria and click Start.");
    return IUP_DEFAULT;
}

static int uiToggleControls(Ihandle *ih, int state) {
    Ihandle *controls = (Ihandle*)IupGetAttribute(ih, CONTROLS_HANDLE);
    short *target = (short*)IupGetAttribute(ih, SYNCED_VALUE);
    int controlsActive = IupGetInt(controls, "ACTIVE");
    if (controlsActive && !state) {
        IupSetAttribute(controls, "ACTIVE", "NO");
        InterlockedExchange16(target, I2S(state));
    } else if (!controlsActive && state) {
        IupSetAttribute(controls, "ACTIVE", "YES");
        InterlockedExchange16(target, I2S(state));
    }

    return IUP_DEFAULT;
}

static BOOL pollActiveProcessFilter(void) {
    BOOL processExited = FALSE;
    unsigned endpointCount = 0;
    char *value = divertGetProcessFilter(&endpointCount, &processExited);
    if (processExited || !processTargetIsAlive()) {
        free(value);
        uiStopCb(filterButton);
        showStatus("Target exited. Filtering stopped; choose a running process.");
        return FALSE;
    }
    if (value) {
        showProcessFilter(value);
        showProcessStatus(TRUE, endpointCount);
    } else {
        showProcessFilter("false");
        showStatus("Current process filter unavailable. Waiting for refresh.");
    }
    free(value);
    return TRUE;
}

static int uiTimerCb(Ihandle *ih) {
    int ix;
    UNREFERENCED_PARAMETER(ih);
    if (processPid && !pollActiveProcessFilter()) return IUP_DEFAULT;
    if (filtering && !divertIsRunning()) {
        uiStopCb(filterButton);
        showStatus("Packet capture stopped unexpectedly. No traffic is being modified.");
        return IUP_DEFAULT;
    }
    for (ix = 0; ix < MODULE_CNT; ++ix) {
        if (modules[ix]->processTriggered) {
            IupSetAttribute(modules[ix]->iconHandle, "IMAGE", "doing_icon");
            InterlockedAnd16(&(modules[ix]->processTriggered), 0);
        } else {
            IupSetAttribute(modules[ix]->iconHandle, "IMAGE", "none_icon");
        }
    }

    // update global send status icon
    switch (sendState)
    {
    case SEND_STATUS_NONE:
        IupSetAttribute(stateIcon, "IMAGE", "none_icon");
        break;
    case SEND_STATUS_SEND:
        IupSetAttribute(stateIcon, "IMAGE", "doing_icon");
        InterlockedAnd16(&sendState, SEND_STATUS_NONE);
        break;
    case SEND_STATUS_FAIL:
        IupSetAttribute(stateIcon, "IMAGE", "error_icon");
        InterlockedAnd16(&sendState, SEND_STATUS_NONE);
        break;
    }

    return IUP_DEFAULT;
}

static int uiTimeoutCb(Ihandle *ih) {
    UNREFERENCED_PARAMETER(ih);
    return IUP_CLOSE;
 }

static int uiListSelectCb(Ihandle *ih, char *text, int item, int state) {
    UNREFERENCED_PARAMETER(text);
    UNREFERENCED_PARAMETER(ih);
    if (!filtering && !processPid && state == 1 && item > 0 && (UINT)item <= filtersSize) {
        IupSetAttribute(filterText, "VALUE", filters[item-1].filterValue);
    }
    return IUP_DEFAULT;
}

static int uiFilterTextCb(Ihandle *ih)  {
    UNREFERENCED_PARAMETER(ih);
    // unselect list
    if (!processPid) IupSetAttribute(filterSelectList, "VALUE", "0");
    return IUP_DEFAULT;
}

static void uiSetupModule(Module *module, Ihandle *parent) {
    Ihandle *groupBox, *toggle, *controls, *icon;
    groupBox = IupHbox(
        icon = IupLabel(NULL),
        toggle = IupToggle(module->displayName, NULL),
        IupFill(),
        controls = module->setupUIFunc(),
        NULL
    );
    IupSetAttribute(groupBox, "EXPAND", "HORIZONTAL");
    IupSetAttribute(groupBox, "ALIGNMENT", "ACENTER");
    IupSetAttribute(controls, "ALIGNMENT", "ACENTER");
    IupAppend(parent, groupBox);

    // set controls as attribute to toggle and enable toggle callback
    IupSetCallback(toggle, "ACTION", (Icallback)uiToggleControls);
    IupSetAttribute(toggle, CONTROLS_HANDLE, (char*)controls);
    IupSetAttribute(toggle, SYNCED_VALUE, (char*)module->enabledFlag);
    IupSetAttribute(controls, "ACTIVE", "NO"); // startup as inactive
    IupSetAttribute(controls, "NCGAP", "4"); // startup as inactive

    // set default icon
    IupSetAttribute(icon, "IMAGE", "none_icon");
    IupSetAttribute(icon, "PADDING", "4x");
    module->iconHandle = icon;

    // parameterize toggle
    if (parameterized) {
        setFromParameter(toggle, "VALUE", module->shortName);
    }
}

int main(int argc, char* argv[]) {
    LOG("Is Run As Admin: %d", IsRunAsAdmin());
    LOG("Is Elevated: %d", IsElevated());
    init(argc, argv);
    startup();
    cleanup();
    return 0;
}
