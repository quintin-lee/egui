/*
 * egui_version.h - compile-time semantic version metadata for eGUI.
 */
#ifndef EGUI_VERSION_H
#define EGUI_VERSION_H

#define EGUI_VERSION_MAJOR 0u
#define EGUI_VERSION_MINOR 3u
#define EGUI_VERSION_PATCH 0u

#define EGUI_VERSION_HEX \
    (((EGUI_VERSION_MAJOR) << 16) | ((EGUI_VERSION_MINOR) << 8) | (EGUI_VERSION_PATCH))

#define EGUI_VERSION_STR "0.3.0"

#endif /* EGUI_VERSION_H */
