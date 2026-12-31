#pragma once

#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QString>

// Off unless asked for: QT_LOGGING_RULES="downword.timing.info=true"
inline const QLoggingCategory &timingLog()
{
    static const QLoggingCategory category("downword.timing", QtWarningMsg);
    return category;
}

// Reports a step that holds up the window for longer than it should.
class SlowStep
{
public:
    SlowStep(QString what, int limitMs) : m_what(std::move(what)), m_limit(limitMs) { m_timer.start(); }
    ~SlowStep()
    {
        if (m_timer.elapsed() >= m_limit)
            qCInfo(timingLog).noquote() << m_what << m_timer.elapsed() << "ms";
    }
    Q_DISABLE_COPY_MOVE(SlowStep)

private:
    const QString m_what;
    const int m_limit;
    QElapsedTimer m_timer;
};
