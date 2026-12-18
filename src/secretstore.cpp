#include "secretstore.h"

#include <Secrets/createcollectionrequest.h>
#include <Secrets/deletesecretrequest.h>
#include <Secrets/result.h>
#include <Secrets/secret.h>
#include <Secrets/storedsecretrequest.h>
#include <Secrets/storesecretrequest.h>

#include <QCryptographicHash>

using namespace Sailfish::Secrets;

namespace {
const char *const kCollection = "harbour-fernablage";

QString describe(const Result &result)
{
    return QStringLiteral("%1 (error %2)").arg(result.errorMessage()).arg(int(result.errorCode()));
}
}

SecretStore::SecretStore(QObject *parent) : QObject(parent)
{
}

QString SecretStore::nameFor(const QString &credentialKey) const
{
    return QStringLiteral("pw") + QString::fromLatin1(
                QCryptographicHash::hash(credentialKey.toUtf8(), QCryptographicHash::Sha1).toHex());
}

// Preferred first: the encrypted storage plugin; otherwise the daemon's plain
// storage plugin, which together with the encryption plugin protects the data
// just the same (some images ship without the encrypted storage plugin).
QStringList SecretStore::storagePlugins() const
{
    return QStringList() << SecretManager::DefaultEncryptedStoragePluginName
                         << SecretManager::DefaultStoragePluginName;
}

Secret::Identifier SecretStore::identifier(const QString &name, const QString &plugin) const
{
    return Secret::Identifier(name, QLatin1String(kCollection), plugin);
}

bool SecretStore::ensureCollection()
{
    if (!m_plugin.isEmpty())
        return true;

    QString lastError;
    const QStringList plugins = storagePlugins();
    for (int i = 0; i < plugins.size(); ++i) {
        CreateCollectionRequest request;
        request.setManager(&m_manager);
        request.setCollectionName(QLatin1String(kCollection));
        request.setStoragePluginName(plugins.at(i));
        request.setEncryptionPluginName(SecretManager::DefaultEncryptionPluginName);
        request.setAccessControlMode(SecretManager::OwnerOnlyMode);
        request.setCollectionLockType(CreateCollectionRequest::DeviceLock);
        request.setDeviceLockUnlockSemantic(SecretManager::DeviceLockKeepUnlocked);
        request.setUserInteractionMode(SecretManager::SystemInteraction);
        request.startRequest();
        request.waitForFinished();

        const Result result = request.result();
        if (result.code() == Result::Succeeded || result.errorCode() == Result::CollectionAlreadyExistsError) {
            m_plugin = plugins.at(i);
            return true;
        }
        lastError = describe(result);
        if (result.errorCode() != Result::InvalidExtensionPluginError)
            break;                      // another kind of problem: a second plugin will not help
    }
    m_error = lastError;
    return false;
}

// One attempt; the name must be free
bool SecretStore::storeNew(const QString &name, const QString &value)
{
    Secret secret(identifier(name, m_plugin));
    secret.setData(value.toUtf8());

    StoreSecretRequest request;
    request.setManager(&m_manager);
    request.setSecretStorageType(StoreSecretRequest::CollectionSecret);
    request.setUserInteractionMode(SecretManager::SystemInteraction);
    request.setSecret(secret);
    request.startRequest();
    request.waitForFinished();

    if (request.result().code() != Result::Succeeded) {
        m_error = describe(request.result());
        return false;
    }
    return true;
}

bool SecretStore::store(const QString &name, const QString &value)
{
    m_error.clear();
    if (name.isEmpty() || value.isEmpty()) {
        m_error = QStringLiteral("empty name or value");
        return false;
    }
    if (!ensureCollection())
        return false;

    // A secret cannot be overwritten (SecretAlreadyExistsError): replace it,
    // and put the old one back if the new one cannot be stored.
    const QString old = load(name);
    if (old == value)
        return true;
    if (!old.isEmpty())
        remove(name);
    m_error.clear();
    if (storeNew(name, value))
        return true;
    if (old.isEmpty()) {
        // perhaps there is one that could not be read (or is empty)
        const QString first = m_error;
        remove(name);
        m_error.clear();
        if (storeNew(name, value))
            return true;
        if (m_error.isEmpty())
            m_error = first;
        return false;
    }
    const QString error = m_error;
    storeNew(name, old);
    m_error = error;
    return false;
}

QString SecretStore::load(const QString &name)
{
    m_error.clear();
    const QStringList candidates = m_plugin.isEmpty() ? storagePlugins() : QStringList(m_plugin);
    for (int i = 0; i < candidates.size(); ++i) {
        StoredSecretRequest request;
        request.setManager(&m_manager);
        request.setIdentifier(identifier(name, candidates.at(i)));
        request.setUserInteractionMode(SecretManager::SystemInteraction);
        request.startRequest();
        request.waitForFinished();

        if (request.result().code() == Result::Succeeded) {
            m_plugin = candidates.at(i);
            return QString::fromUtf8(request.secret().data());
        }
        m_error = describe(request.result());
    }
    return QString();
}

bool SecretStore::remove(const QString &name)
{
    m_error.clear();
    bool ok = false;
    const QStringList candidates = m_plugin.isEmpty() ? storagePlugins() : QStringList(m_plugin);
    for (int i = 0; i < candidates.size(); ++i) {
        DeleteSecretRequest request;
        request.setManager(&m_manager);
        request.setIdentifier(identifier(name, candidates.at(i)));
        request.setUserInteractionMode(SecretManager::SystemInteraction);
        request.startRequest();
        request.waitForFinished();

        const Result result = request.result();
        if (result.code() == Result::Succeeded
                || result.errorCode() == Result::InvalidSecretIdentifierError
                || result.errorCode() == Result::InvalidCollectionError)
            ok = true;                  // deleted, or nothing there to delete
        else
            m_error = describe(result);
    }
    return ok;
}
