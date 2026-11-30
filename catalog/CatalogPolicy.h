#pragma once

#include <cstdint>
#include <json/json.h>
#include <string>

namespace mirage::catalog
{
std::string environment(const char *name, const std::string &fallback = {});
std::uint16_t parsePort(const std::string &value);
bool isUuid(const std::string &value);
bool isSku(const std::string &value);
bool isSecret(const std::string &value);
bool isServiceOrigin(const std::string &value);
bool isTrustedOrigin(const std::string &value);
bool isHttpsUrl(const std::string &value);
bool isCatalogImage(const std::string &value, const std::string &origin);
std::string toJson(const Json::Value &value);
Json::Value fromJson(const std::string &text);
std::string digest(const std::string &value);
std::string randomSecret();
std::string qrCode(char kind, const std::string &id, const std::string &secret);
std::string verifyCode(char kind, const std::string &code, const std::string &secret);
std::string renderQr(const std::string &payload);
}
