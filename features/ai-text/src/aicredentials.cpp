#include "aicredentials.h"
#include <QByteArray>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincred.h>
#include <wincrypt.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace h2d {
namespace {

constexpr wchar_t kCredentialComment[] = L"picture-editing";
constexpr wchar_t kEncryptedDesc[] = L"QtKeychain-encrypted data";
constexpr wchar_t kAttributeKeyword[] = L"QtKeychain Attrib";
constexpr size_t kMaxAttributeSize = 256;
constexpr size_t kMaxAttributeCount = 64;
constexpr size_t kMaxProtectedBlobSize = CRED_MAX_CREDENTIAL_BLOB_SIZE + kMaxAttributeSize * kMaxAttributeCount;

bool validProviderId(const QString &id) {
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    return pattern.match(id).hasMatch();
}

std::wstring targetNameFor(const QString &providerId) {
    const QString full = QStringLiteral("EditHere.AI/provider/") + providerId;
    return std::wstring(reinterpret_cast<const wchar_t *>(full.utf16()), static_cast<size_t>(full.size()));
}

void wipeBytes(QByteArray &bytes) {
    if (!bytes.isEmpty())
        SecureZeroMemory(bytes.data(), static_cast<size_t>(bytes.size()));
}

bool protectBlob(const QByteArray &plain, QByteArray *encrypted, DWORD *errorOut) {
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(plain.constData()));
    inBlob.cbData = static_cast<DWORD>(plain.size());
    DATA_BLOB outBlob{};
    if (!CryptProtectData(&inBlob, kEncryptedDesc, nullptr, nullptr, nullptr, 0, &outBlob)) {
        if (errorOut) *errorOut = GetLastError();
        return false;
    }
    *encrypted = QByteArray(reinterpret_cast<const char *>(outBlob.pbData), static_cast<qsizetype>(outBlob.cbData));
    LocalFree(outBlob.pbData);
    return true;
}

bool unprotectBlob(const QByteArray &encrypted, QByteArray *plain, DWORD *errorOut) {
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(encrypted.constData()));
    inBlob.cbData = static_cast<DWORD>(encrypted.size());
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, 0, &outBlob)) {
        if (errorOut) *errorOut = GetLastError();
        return false;
    }
    *plain = QByteArray(reinterpret_cast<const char *>(outBlob.pbData), static_cast<qsizetype>(outBlob.cbData));
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return true;
}

} // namespace

AiCredentials::AiCredentials(QObject *parent) : QObject(parent) {}

void AiCredentials::load(const QString &providerId) {
    if (!validProviderId(providerId)) {
        QTimer::singleShot(0, this, [this] { emit failed(tr("无法读取密钥：API 提供商标识无效。")); });
        return;
    }
    const std::wstring target = targetNameFor(providerId);
    PCREDENTIALW cred = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred)) {
        const DWORD err = GetLastError();
        if (err == ERROR_NOT_FOUND) {
            QTimer::singleShot(0, this, [this, providerId] { emit loaded(providerId, {}); });
        } else {
            QTimer::singleShot(0, this, [this, err] {
                emit failed(tr("无法读取系统凭据库中的 API Key（错误 %1）。").arg(static_cast<qulonglong>(err)));
            });
        }
        return;
    }

    QByteArray secret;
    DWORD decryptError = 0;
    bool ok = true;
    if (cred->AttributeCount == 0) {
        secret = QByteArray(reinterpret_cast<const char *>(cred->CredentialBlob),
                            static_cast<qsizetype>(cred->CredentialBlobSize));
    } else {
        QByteArray encrypted;
        encrypted.reserve(static_cast<qsizetype>(cred->CredentialBlobSize + cred->AttributeCount * kMaxAttributeSize));
        encrypted.append(reinterpret_cast<const char *>(cred->CredentialBlob),
                         static_cast<qsizetype>(cred->CredentialBlobSize));
        for (DWORD i = 0; i < cred->AttributeCount; ++i) {
            encrypted.append(reinterpret_cast<const char *>(cred->Attributes[i].Value),
                             static_cast<qsizetype>(cred->Attributes[i].ValueSize));
        }
        ok = unprotectBlob(encrypted, &secret, &decryptError);
    }
    CredFree(cred);

    if (!ok) {
        QTimer::singleShot(0, this, [this, decryptError] {
            emit failed(tr("无法读取系统凭据库中的 API Key（错误 %1）。").arg(static_cast<qulonglong>(decryptError)));
        });
        return;
    }
    const QString text = QString::fromUtf8(secret);
    wipeBytes(secret);
    QTimer::singleShot(0, this, [this, providerId, text] { emit loaded(providerId, text); });
}

void AiCredentials::save(const QString &providerId, const QString &key) {
    if (!validProviderId(providerId) || key.trimmed().isEmpty() || key.size() > 16384 ||
        key.contains(QChar::Null) || key.contains('\r') || key.contains('\n')) {
        QTimer::singleShot(0, this, [this] { emit failed(tr("请输入有效的 API Key 后再保存。")); });
        return;
    }

    std::wstring target = targetNameFor(providerId);
    QByteArray utf8 = key.trimmed().toUtf8();
    CREDENTIALW cred{};
    cred.Comment = const_cast<wchar_t *>(kCredentialComment);
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = target.data();
    cred.Persist = CRED_PERSIST_ENTERPRISE;

    QByteArray protectedBuf;
    std::vector<CREDENTIAL_ATTRIBUTEW> attributes;
    DWORD err = 0;
    bool ok = false;

    if (static_cast<size_t>(utf8.size()) < CRED_MAX_CREDENTIAL_BLOB_SIZE) {
        cred.CredentialBlob = reinterpret_cast<LPBYTE>(utf8.data());
        cred.CredentialBlobSize = static_cast<DWORD>(utf8.size());
        ok = CredWriteW(&cred, 0) != FALSE;
        if (!ok) err = GetLastError();
    } else if (protectBlob(utf8, &protectedBuf, &err)) {
        if (static_cast<size_t>(protectedBuf.size()) > kMaxProtectedBlobSize) {
            err = ERROR_INVALID_PARAMETER;
        } else {
            size_t pos = 0;
            const size_t total = static_cast<size_t>(protectedBuf.size());
            const size_t headSize = std::min<size_t>(CRED_MAX_CREDENTIAL_BLOB_SIZE, total);
            cred.CredentialBlob = reinterpret_cast<LPBYTE>(protectedBuf.data());
            cred.CredentialBlobSize = static_cast<DWORD>(headSize);
            pos += headSize;

            const size_t remaining = total - pos;
            const size_t attrCount = (remaining + kMaxAttributeSize - 1) / kMaxAttributeSize;
            attributes.resize(attrCount);
            cred.AttributeCount = static_cast<DWORD>(attrCount);
            cred.Attributes = attributes.data();
            for (size_t i = 0; i < attrCount; ++i) {
                const size_t chunk = std::min<size_t>(kMaxAttributeSize, total - pos);
                attributes[i].Keyword = const_cast<wchar_t *>(kAttributeKeyword);
                attributes[i].Flags = 0;
                attributes[i].Value = reinterpret_cast<LPBYTE>(protectedBuf.data() + pos);
                attributes[i].ValueSize = static_cast<DWORD>(chunk);
                pos += chunk;
            }
            ok = CredWriteW(&cred, 0) != FALSE;
            if (!ok) err = GetLastError();
        }
    }

    wipeBytes(utf8);
    if (ok) {
        QTimer::singleShot(0, this, [this, providerId] { emit saved(providerId); });
    } else {
        QTimer::singleShot(0, this, [this, err] {
            emit failed(tr("API Key 未保存：无法写入系统凭据库（错误 %1）。").arg(static_cast<qulonglong>(err)));
        });
    }
}

void AiCredentials::remove(const QString &providerId) {
    if (!validProviderId(providerId)) {
        QTimer::singleShot(0, this, [this] { emit failed(tr("无法删除密钥：API 提供商标识无效。")); });
        return;
    }
    const std::wstring target = targetNameFor(providerId);
    const BOOL deleted = CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
    const DWORD err = deleted ? ERROR_SUCCESS : GetLastError();
    if (deleted || err == ERROR_NOT_FOUND) {
        QTimer::singleShot(0, this, [this, providerId] { emit removed(providerId); });
    } else {
        QTimer::singleShot(0, this, [this, err] {
            emit failed(tr("API Key 未删除：无法访问系统凭据库（错误 %1）。").arg(static_cast<qulonglong>(err)));
        });
    }
}

} // namespace h2d
