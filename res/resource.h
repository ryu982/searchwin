#ifndef SEARCHWIN_RESOURCE_H
#define SEARCHWIN_RESOURCE_H

#define IDI_APP_ICON        101

/* Control IDs */
#define IDC_SEARCH_EDIT     1001
#define IDC_CLEAR_BTN       1002
#define IDC_RESULT_LIST     1003
#define IDC_STATUS_BAR      1004
#define IDC_ADD_FOLDER_BTN  1005
#define IDC_REINDEX_BTN     1006

/* Option Toggles */
#define IDC_OPT_VIRTUAL     1010
#define IDC_OPT_CASE        1011
#define IDC_OPT_PATH        1012
#define IDC_OPT_REGEX       1013

/* Category Filter Tabs (1020..1027) */
#define IDC_CAT_BASE        1020
#define IDC_CAT_ALL         1020
#define IDC_CAT_FOLDER      1021
#define IDC_CAT_DOC         1022
#define IDC_CAT_IMAGE       1023
#define IDC_CAT_VIDEO       1024
#define IDC_CAT_AUDIO       1025
#define IDC_CAT_ARCHIVE     1026
#define IDC_CAT_CODE        1027
#define IDC_CAT_COUNT       8

/* Dynamic Drive Check/Pill Buttons (1100..1163) */
#define IDC_DRIVE_BTN_BASE  1100
#define IDC_DRIVE_BTN_MAX   1163

/* Context & Tray Menu Commands */
#define IDM_OPEN_ITEM       2001
#define IDM_OPEN_FOLDER     2002
#define IDM_COPY_FULLPATH   2003
#define IDM_COPY_NAME       2004
#define IDM_COPY_FILE       2005
#define IDM_PROPERTIES      2006
#define IDM_DELETE_RECYCLE  2007
#define IDM_REINDEX_ALL     2010
#define IDM_ADD_CUSTOM_DIR  2011
#define IDM_REMOVE_CUSTOM   2012
#define IDM_EXPORT_CSV      2013
#define IDM_HELP_SYNTAX     2014
#define IDM_TOGGLE_ADMIN    2015
#define IDM_OPEN_SETTINGS   2016
#define IDM_HIDE_TO_TRAY    2017
#define IDM_FOCUS_SEARCH    2018
#define IDM_CLEAR_SEARCH    2019
#define IDM_VIEW_TOPMOST    2020
#define IDM_VIEW_HIDDEN     2021
#define IDM_VIEW_HIGHLIGHT  2022
#define IDM_VIEW_VIRTUAL    2023
#define IDM_VIEW_FULLPATH   2024
#define IDM_VIEW_CASE       2025
#define IDM_VIEW_REGEX      2026
#define IDM_SET_WATCHER     2027
#define IDM_SET_MIN_TRAY    2028
#define IDM_HELP_ABOUT      2029

#define IDM_TRAY_SHOW       2101
#define IDM_TRAY_SETTINGS   2102
#define IDM_TRAY_REINDEX    2103
#define IDM_TRAY_EXIT       2104

#endif /* SEARCHWIN_RESOURCE_H */
