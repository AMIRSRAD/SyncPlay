#pragma once

#include <QtTest>
#include <cstdio>
#include <windows.h>

// QTest's own console output does not reach a pipe on this Qt build; its file output does.
inline int runTests(QObject* tests, QStringList args) {
    QTemporaryDir dir;
    // SYNCPLAY_TEST_LOG keeps it, for a test that crashes.
    const QString log = qEnvironmentVariable("SYNCPLAY_TEST_LOG", dir.path() + "/log.txt");
    args << "-o" << log + ",txt";
    const int result = QTest::qExec(tests, args);
    QFile f(log);
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray text = f.readAll();
        std::fwrite(text.constData(), 1, size_t(text.size()), stdout);
    }
    std::fflush(stdout);
    return result;
}
