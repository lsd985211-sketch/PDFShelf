#pragma once
#include <string>
#include <map>
#include <filesystem>
#include "json.h"

namespace maintenance {
extern const char *VERSION;
struct BackupEntry { std::string sha256; int notes = 0; bool hasNotes = false; };
std::map<std::string, BackupEntry> snapshot(const std::filesystem::path &profile, const std::filesystem::path &dest);
std::map<std::string, BackupEntry> preview(const std::filesystem::path &dest);
int recover_missing(const std::filesystem::path &profile, const std::filesystem::path &source,
                    const std::map<std::string, BackupEntry> &files);
int verify_release(const std::filesystem::path &app);
void storage_after_upgrade(const std::filesystem::path &profile, const std::filesystem::path &app, const std::string &fresh);
int finish_files(const std::filesystem::path &app, const std::filesystem::path &profile);
int upgrade_links(const std::filesystem::path &profile, bool rollback, const std::string &rollbackId);
int preflight(const std::filesystem::path &app, const std::filesystem::path &staged, bool close);
bool is_personal_file(const std::string &name);
}
