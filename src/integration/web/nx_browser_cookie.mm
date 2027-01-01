#if defined(__APPLE__)

#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include "nx_web.hpp"

#include <CommonCrypto/CommonCrypto.h>
#include <CommonCrypto/CommonKeyDerivation.h>
#include <CommonCrypto/CommonCryptor.h>
#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <unistd.h>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace nxweb {
namespace {

NSString *nx_string(const std::string &s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

std::string nx_std(NSString *s) {
    return s ? std::string(s.UTF8String ?: "") : std::string();
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_directory(const std::string &path) {
    BOOL directory = NO;
    return [[NSFileManager defaultManager] fileExistsAtPath:nx_string(path) isDirectory:&directory] && directory;
}

bool is_regular_file(const std::string &path) {
    BOOL directory = NO;
    return [[NSFileManager defaultManager] fileExistsAtPath:nx_string(path) isDirectory:&directory] && !directory;
}

std::string bundle_identifier(const std::string &app_path) {
    NSString *plistPath = [nx_string(app_path) stringByAppendingPathComponent:@"Contents/Info.plist"];
    NSData *data = [NSData dataWithContentsOfFile:plistPath];
    if (!data) return "";
    NSDictionary *dict = [NSPropertyListSerialization propertyListWithData:data
                                                                   options:0
                                                                    format:NULL
                                                                     error:NULL];
    return nx_std(dict ? dict[@"CFBundleIdentifier"] : nil);
}

void find_cookie_dbs(const std::string &directory, int depth,
                     std::vector<std::string> &out) {
    if (depth > 5 || out.size() >= 8) return;
    NSArray *names = [[NSFileManager defaultManager]
        contentsOfDirectoryAtPath:nx_string(directory) error:NULL];
    if (!names) return;
    for (NSString *nameObj in names) {
        const std::string name = nx_std(nameObj);
        const std::string path = directory + "/" + name;
        BOOL directoryEntry = NO;
        if (![[NSFileManager defaultManager] fileExistsAtPath:nx_string(path)
                                                  isDirectory:&directoryEntry]) continue;
        if (!directoryEntry) {
            if (name == "Cookies") {
                const std::string parent = [[nx_string(path) stringByDeletingLastPathComponent] lastPathComponent].UTF8String;
                if (parent == "Default" || parent.rfind("Profile ", 0) == 0) out.push_back(path);
            }
            continue;
        }
        if (name == ".git" || name == ".DS_Store") continue;
        find_cookie_dbs(path, depth + 1, out);
        if (out.size() >= 8) return;
    }
}

std::vector<std::string> cookie_database_candidates(const std::string &app_path) {
    std::vector<std::string> out;
    if (is_regular_file(app_path) &&
        [[nx_string(app_path) lastPathComponent] isEqualToString:@"Cookies"])
        return {app_path};

    const std::string identifier = bundle_identifier(app_path);
    NSString *appName = [[nx_string(app_path) stringByStandardizingPath] lastPathComponent];
    appName = [appName stringByDeletingPathExtension];
    const std::string support = nx_std([NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support"]);
    std::vector<std::string> roots;
    if (!identifier.empty()) {
        roots.push_back(support + "/" + identifier);
        roots.push_back(support + "/" + nx_std([nx_string(identifier) componentsSeparatedByString:@"."].lastObject));
    }
    roots.push_back(support + "/" + nx_std(appName));
    for (const std::string &root : roots) {
        if (!is_directory(root)) continue;
        find_cookie_dbs(root, 0, out);
        if (!out.empty()) break;
    }
    // app バンドル名と bundle id が一致しないブラウザもある。
    // この場合だけ Application Support 全体を浅く探す。
    if (out.empty()) find_cookie_dbs(support, 0, out);
    if (out.size() > 8) out.resize(8);
    return out;
}

std::vector<std::string> keychain_service_names(const std::string &app_path,
                                                 const std::string &identifier) {
    NSString *appName = [[nx_string(app_path) stringByStandardizingPath] lastPathComponent];
    appName = [appName stringByDeletingPathExtension];
    std::string plainApp = nx_std(appName);
    std::string last = identifier;
    size_t dot = last.rfind('.');
    if (dot != std::string::npos) last = last.substr(dot + 1);
    std::vector<std::string> names;
    auto add = [&](const std::string &name) {
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end())
            names.push_back(name + " Safe Storage");
    };
    add(last);
    add(plainApp);
    if (lower(identifier).find("brave") != std::string::npos ||
        lower(plainApp).find("brave") != std::string::npos) add("Brave");
    if (lower(identifier).find("chrome") != std::string::npos ||
        lower(plainApp).find("chrome") != std::string::npos) add("Chrome");
    return names;
}

// 既存のブラウザが使う Safe Storage は legacy Keychain API で読める。
// 非推奨警告をこの関数だけに限定する。
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
std::string keychain_password(const std::vector<std::string> &services) {
    for (const std::string &service : services) {
        UInt32 length = 0;
        void *data = nullptr;
        const OSStatus status = SecKeychainFindGenericPassword(
            nullptr, service.size(), service.c_str(), 0, nullptr, &length, &data, nullptr);
        if (status == noErr && data && length) {
            std::string password(static_cast<const char *>(data), length);
            SecKeychainItemFreeContent(nullptr, data);
            data = nullptr;
            if (!password.empty()) return password;
        }
        if (data) SecKeychainItemFreeContent(nullptr, data);
    }
    return "";
}
#pragma clang diagnostic pop

bool derive_key(const std::string &password, uint8_t key[16]) {
    static const uint8_t salt[] = "saltysalt";
    const int result = CCKeyDerivationPBKDF(kCCPBKDF2,
                                           password.data(), password.size(),
                                           salt, sizeof(salt) - 1,
                                           kCCPRFHmacAlgSHA1, 1003, key, 16);
    return result == kCCSuccess;
}

std::string decrypt_cookie(const uint8_t *bytes, size_t size,
                           const uint8_t key[16], bool &supported) {
    supported = true;
    if (!bytes || size == 0) return "";
    if (size >= 3 && std::memcmp(bytes, "v10", 3) == 0) {
        if (size <= 19) return "";
        const uint8_t *iv = bytes + 3;
        const uint8_t *ciphertext = bytes + 19;
        const size_t ciphertext_size = size - 19;
        std::vector<uint8_t> output(ciphertext_size + kCCBlockSizeAES128);
        size_t output_size = 0;
        const CCCryptorStatus status = CCCrypt(kCCDecrypt, kCCAlgorithmAES128,
                                                kCCOptionPKCS7Padding,
                                                key, 16, iv,
                                                ciphertext, ciphertext_size,
                                                output.data(), output.size(), &output_size);
        if (status != kCCSuccess) {
            // 一部のバージョンは padding を付けずに保存する。
            const CCCryptorStatus plain = CCCrypt(kCCDecrypt, kCCAlgorithmAES128, 0,
                                                   key, 16, iv,
                                                   ciphertext, ciphertext_size,
                                                   output.data(), output.size(), &output_size);
            if (plain != kCCSuccess) return "";
        }
        while (output_size && output[output_size - 1] == 0) --output_size;
        return std::string(reinterpret_cast<const char *>(output.data()), output_size);
    }
    if (size >= 3 && std::memcmp(bytes, "v11", 3) == 0) {
        supported = false; // v11 の鍵派生はブラウザ版によって異なる
        return "";
    }
    // 旧形式の平文 value が入っている DB も読む。
    return std::string(reinterpret_cast<const char *>(bytes), size);
}

std::string sqlite_column_text(sqlite3_stmt *statement, int column) {
    const void *bytes = sqlite3_column_blob(statement, column);
    const int size = sqlite3_column_bytes(statement, column);
    if (!bytes || size <= 0) return "";
    return std::string(static_cast<const char *>(bytes), static_cast<size_t>(size));
}

std::string temporary_copy(const std::string &database) {
    char path[] = "/tmp/neodax-cookies-XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) return "";
    close(fd);
    NSFileManager *manager = [NSFileManager defaultManager];
    if (![manager removeItemAtPath:nx_string(path) error:NULL] ||
        ![manager copyItemAtPath:nx_string(database) toPath:nx_string(path) error:NULL]) {
        [manager removeItemAtPath:nx_string(path) error:NULL];
        return "";
    }
    return path;
}

} // namespace

std::string read_browser_cookies(const std::string &app_or_db_path,
                                 const std::string &host_filter,
                                 const std::string &output_path,
                                 std::string &error) {
    error.clear();
    if (app_or_db_path.empty()) {
        error = "browser app path or Cookies DB is required";
        return "";
    }
    const std::vector<std::string> databases = cookie_database_candidates(app_or_db_path);
    if (databases.empty()) {
        error = "cookie DB not found: " + app_or_db_path;
        return "";
    }
    const std::string identifier = bundle_identifier(app_or_db_path);
    const std::string password = keychain_password(keychain_service_names(app_or_db_path, identifier));
    uint8_t key[16] = {0};
    const bool have_key = !password.empty() && derive_key(password, key);

    std::map<std::string, std::vector<std::pair<std::string, std::string>>> by_host;
    size_t added = 0;
    size_t unsupported = 0;
    bool missing_key = false;
    const std::string filter = lower(host_filter);
    for (const std::string &database : databases) {
        const std::string copy = temporary_copy(database);
        if (copy.empty()) continue;
        sqlite3 *db = nullptr;
        if (sqlite3_open_v2(copy.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
            if (db) sqlite3_close(db);
            [[NSFileManager defaultManager] removeItemAtPath:nx_string(copy) error:NULL];
            continue;
        }
        sqlite3_stmt *statement = nullptr;
        const char *sql = "SELECT host_key,name,encrypted_value,value FROM cookies";
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) == SQLITE_OK) {
            while (sqlite3_step(statement) == SQLITE_ROW) {
                std::string host = sqlite_column_text(statement, 0);
                const std::string name = sqlite_column_text(statement, 1);
                const std::string encrypted = sqlite_column_text(statement, 2);
                const std::string plain = sqlite_column_text(statement, 3);
                if (!host.empty() && host[0] == '.') host.erase(host.begin());
                if (!filter.empty() && lower(host).find(filter) == std::string::npos) continue;
                std::string value;
                if (!encrypted.empty()) {
                    if (!have_key && encrypted.size() >= 3 &&
                        std::memcmp(encrypted.data(), "v10", 3) == 0) {
                        missing_key = true;
                        continue;
                    }
                    bool supported = true;
                    value = decrypt_cookie(reinterpret_cast<const uint8_t *>(encrypted.data()),
                                           encrypted.size(), key, supported);
                    if (!supported) { ++unsupported; continue; }
                } else value = plain;
                if (value.empty() || name.empty()) continue;
                // Cookie ヘッダは name=value を ; でつなぐ。値そのものは出さない。
                by_host[host].push_back({name, value});
                ++added;
            }
            sqlite3_finalize(statement);
        }
        sqlite3_close(db);
        [[NSFileManager defaultManager] removeItemAtPath:nx_string(copy) error:NULL];
    }
    if (added == 0) {
        error = missing_key ? "browser Safe Storage key not found"
                            : unsupported ? "encrypted cookie format is not supported"
                                          : "no readable cookies";
        return "";
    }

    std::ofstream output(output_path, std::ios::binary | std::ios::app);
    if (!output) { error = "cannot write " + output_path; return ""; }
    for (const auto &entry : by_host) {
        std::string header;
        for (const auto &cookie : entry.second) {
            if (!header.empty()) header += "; ";
            header += cookie.first + "=" + cookie.second;
        }
        output << hex_encode(entry.first) << '\t' << hex_encode(header) << '\n';
    }
    output.close();
    return std::to_string(added);
}

} // namespace nxweb

#endif /* __APPLE__ */
