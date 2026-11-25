// SPDX-License-Identifier: GPL-3.0-or-later
//
// Keep descriptors 0, 1 and 2 open.
//
// A program started with its standard input, output or error closed hands
// that to everything it starts, and Electron apps cannot take it: they stop
// at launch with "Error: open EBADF ... process.getStderr". Qt's
// QProcess::startDetached and KIO's launchers pass the parent's descriptors
// on as they are, so a closed one has to be mended here, before anything is
// started, and in the child, for a parent that cannot be mended.

#pragma once

#include <QProcess>
#include <QString>
#include <QStringList>

#include <fcntl.h>
#include <unistd.h>

namespace RayeStdio {

// Point every closed descriptor among 0, 1 and 2 at /dev/null. An open one is
// left as it is. Returns how many were mended.
inline int mend()
{
    int mended = 0;
    for (int fd = 0; fd <= 2; ++fd) {
        if (::fcntl(fd, F_GETFD) != -1)
            continue;
        // open() gives the lowest free number, and every lower one was just
        // mended, so it is fd
        const int got = ::open("/dev/null", fd == 0 ? O_RDONLY : O_WRONLY);
        if (got == fd)
            ++mended;
        else if (got > 2)
            ::close(got);
    }
    return mended;
}

// QProcess::startDetached with the three descriptors of the child on
// /dev/null, never closed and never the parent's.
inline bool startDetached(const QString &program, const QStringList &arguments = {}, const QString &workingDirectory = {})
{
    QProcess process;
    process.setProgram(program);
    process.setArguments(arguments);
    if (!workingDirectory.isEmpty())
        process.setWorkingDirectory(workingDirectory);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    return process.startDetached();
}

} // namespace RayeStdio
