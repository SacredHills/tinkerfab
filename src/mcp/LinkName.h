#pragma once
// Where TinkerFab and its helper for AI apps meet: a local pipe or socket that
// only this user can open. Nothing listens on the network.
#include <QCryptographicHash>
#include <QDir>
#include <QString>

namespace tf::mcp {

inline QString linkName()
{
    const QString chosen = qEnvironmentVariable("TINKERFAB_AI_LINK"); // tests
    if (!chosen.isEmpty())
        return chosen;
#ifdef Q_OS_WIN
    const QByteArray who =
        QCryptographicHash::hash(QDir::homePath().toLower().toUtf8(), QCryptographicHash::Sha1);
    return "tinkerfab-ai-" + QString::fromLatin1(who.toHex().left(16));
#else
    // A full path: the temporary folder can differ between two programs.
    return QDir::homePath() + "/.tinkerfab-ai.sock";
#endif
}

} // namespace tf::mcp
