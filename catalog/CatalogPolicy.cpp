#include "CatalogPolicy.h"
#include "../third_party/qrcodegen/qrcodegen.hpp"

#include <cstdlib>
#include <memory>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace mirage::catalog
{
namespace
{
std::string hex(const unsigned char *bytes, std::size_t count)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 * count);
    for (std::size_t i = 0; i < count; ++i)
    {
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 15]);
    }
    return out;
}
}

std::string environment(const char *name, const std::string &fallback)
{
#ifdef _WIN32
    char *value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0)
        return fallback;
    const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
    return value && *value ? value : fallback;
#else
    const auto value = std::getenv(name);
    return value && *value ? value : fallback;
#endif
}
std::uint16_t parsePort(const std::string &value)
{
    std::size_t used = 0;
    const auto port = std::stoi(value, &used);
    if (used != value.size() || port < 1 || port > 65535)
        throw std::invalid_argument("Invalid port.");
    return static_cast<std::uint16_t>(port);
}
bool isUuid(const std::string &value)
{
    static const std::regex pattern("[a-fA-F0-9]{8}-([a-fA-F0-9]{4}-){3}[a-fA-F0-9]{12}");
    return std::regex_match(value, pattern);
}
bool isSku(const std::string &value)
{
    static const std::regex pattern("[A-Za-z0-9_.-]{1,64}");
    return std::regex_match(value, pattern);
}
bool isSecret(const std::string &value)
{
    static const std::regex pattern("[a-f0-9]{64}");
    return std::regex_match(value, pattern);
}
bool isTrustedOrigin(const std::string &value)
{
    static const std::regex pattern(R"(https://[A-Za-z0-9.-]+(:[0-9]{1,5})?)");
    return std::regex_match(value, pattern);
}
bool isServiceOrigin(const std::string &value)
{
    static const std::regex local(R"(http://(127\.0\.0\.1|localhost):[0-9]{1,5})");
    return isTrustedOrigin(value) || std::regex_match(value, local);
}
bool isHttpsUrl(const std::string &value)
{
    static const std::regex pattern(R"(https://[A-Za-z0-9.-]+(:[0-9]{1,5})?([/?#][^\s\\]*)?)");
    return value.size() <= 2048 && std::regex_match(value, pattern);
}
bool isCatalogImage(const std::string &value, const std::string &origin)
{
    return isHttpsUrl(value) && value.compare(0, origin.size() + 1, origin + "/") == 0 &&
           value.find('#') == std::string::npos && value.find_first_of("\r\n") == std::string::npos;
}
std::string toJson(const Json::Value &value)
{
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, value);
}
Json::Value fromJson(const std::string &text)
{
    std::istringstream input(text);
    Json::CharReaderBuilder builder;
    Json::Value value;
    if (!Json::parseFromStream(builder, input, &value, nullptr))
        throw std::runtime_error("Invalid database JSON.");
    return value;
}
std::string digest(const std::string &value)
{
    unsigned char out[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(value.data()), value.size(), out);
    return hex(out, sizeof(out));
}
std::string randomSecret()
{
    unsigned char bytes[32];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1)
        throw std::runtime_error("Random source failed.");
    return hex(bytes, sizeof(bytes));
}
std::string qrCode(char kind, const std::string &id, const std::string &secret)
{
    const std::string data = std::string(1, kind) + "_" + id;
    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (!HMAC(EVP_sha256(), secret.data(), static_cast<int>(secret.size()),
              reinterpret_cast<const unsigned char *>(data.data()), data.size(), hash, &length))
        throw std::runtime_error("QR signing failed.");
    return data + "_" + hex(hash, length);
}
std::string verifyCode(char kind, const std::string &code, const std::string &secret)
{
    if (code.size() != 103 || code[0] != kind || code[1] != '_' || code[38] != '_')
        return {};
    const auto id = code.substr(2, 36);
    if (!isUuid(id))
        return {};
    const auto expected = qrCode(kind, id, secret);
    return CRYPTO_memcmp(expected.data(), code.data(), code.size()) == 0 ? id : "";
}
std::string renderQr(const std::string &payload)
{
    const auto qr = qrcodegen::QrCode::encodeText(payload.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    constexpr int margin = 4;
    const auto size = qr.getSize() + 2 * margin;
    std::ostringstream svg;
    svg << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " << size << ' ' << size
        << "\" shape-rendering=\"crispEdges\"><rect width=\"100%\" height=\"100%\" fill=\"white\"/><path d=\"";
    for (int y = 0; y < qr.getSize(); ++y)
        for (int x = 0; x < qr.getSize(); ++x)
            if (qr.getModule(x, y))
                svg << 'M' << x + margin << ',' << y + margin << "h1v1h-1z";
    svg << "\" fill=\"black\"/></svg>";
    return svg.str();
}
}
