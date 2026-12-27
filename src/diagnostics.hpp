#pragma once

#include <string>

void InitDiagnostics(const std::wstring& settingsPath);
bool SetDiagnosticsEnabled(bool enabled);
bool DiagnosticsEnabled();
// Every event is also remembered in memory, even with diagnostics disabled, so
// that a failure nobody was watching can still be explained afterwards.
void LogEvent(const char* event, const std::string& details = {});
// For frequent samples: written to the optional log, not kept in memory.
void LogSample(const char* event, const std::string& details = {});
// Writes the remembered events to a new file. Returns its path, or nothing.
std::wstring SaveIncident(const std::string& details);
std::wstring DiagnosticsPath();
std::wstring DiagnosticsDirectory();
