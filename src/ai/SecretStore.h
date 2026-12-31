#pragma once

#include <QDBusConnection>
#include <QHash>
#include <QString>

// API key storage, ported from the macOS AISecretStoring protocol
// (AISettingsStore.swift). The macOS implementation uses the Keychain
// (service "madness.downword", account per configuration); the Linux port
// asks the XDG Secret portal (org.freedesktop.portal.Secret) for the per-app
// master secret — portal calls are always allowed inside the sandbox, so the
// Flatpak manifest needs no D-Bus permission — and keeps the keys in the
// app's own settings encrypted with that secret. Keys are never written to
// plain settings files.
namespace ai {

class SecretStore
{
public:
    virtual ~SecretStore() = default;

    // Returns the key for the account, or an empty string when absent or
    // on failure (lastError() then says why).
    virtual QString apiKey(const QString &account) = 0;
    // Stores the key; an empty key deletes the stored secret.
    virtual bool setAPIKey(const QString &account, const QString &key) = 0;

    QString lastError() const { return m_lastError; }

protected:
    QString m_lastError;
};

// In-memory store: tests, and anywhere the portal is unavailable.
class EphemeralSecretStore : public SecretStore
{
public:
    QString apiKey(const QString &account) override;
    bool setAPIKey(const QString &account, const QString &key) override;

private:
    QHash<QString, QString> m_keys;
};

// The per-app master secret from org.freedesktop.portal.Secret, fetched lazily
// on first use; keys are persisted locally encrypted with it. Every call
// fails cleanly (empty key / false + lastError) when the portal is
// unreachable, so callers can surface the problem instead of silently
// falling back to plaintext storage.
class PortalSecretStore : public SecretStore
{
public:
    explicit PortalSecretStore(const QDBusConnection &bus = QDBusConnection::sessionBus());

    QString apiKey(const QString &account) override;
    bool setAPIKey(const QString &account, const QString &key) override;

private:
    bool ensureMasterSecret();
    void loadKeys();
    bool persistKeys();

    QDBusConnection m_bus;
    QByteArray m_master;
    QString m_token;
    QHash<QString, QString> m_keys;
    bool m_loaded = false;
};

} // namespace ai
