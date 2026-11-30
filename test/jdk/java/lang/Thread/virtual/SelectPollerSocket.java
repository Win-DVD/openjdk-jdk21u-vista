/*
 * Copyright (c) 2019, 2022, Oracle and/or its affiliates. All rights reserved.
 * DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
 *
 * This code is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only, as
 * published by the Free Software Foundation.  Oracle designates this
 * particular file as subject to the "Classpath" exception as provided
 * by Oracle in the LICENSE file that accompanied this code.
 *
 * This code is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * version 2 for more details (a copy is included in the LICENSE file that
 * accompanied this code).
 *
 * You should have received a copy of the GNU General Public License version
 * 2 along with this work; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Please contact Oracle, 500 Oracle Parkway, Redwood Shores, CA 94065 USA
 * or visit www.oracle.com if you need additional information or have any
 * questions.
 */
/*
 * @test
 * @summary Virtual-thread socket waits on Windows versions using the select poller
 * @requires (os.family == "windows")
 * @modules java.base/sun.nio.ch
 * @run main/othervm/timeout=60 -Dos.version=5.1 -Djdk.useDirectRegister=false SelectPollerSocket
 * @run main/othervm/timeout=60 -Dos.version=5.1 -Djdk.useDirectRegister=true SelectPollerSocket
 */

import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketException;
import java.net.SocketTimeoutException;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;
import sun.nio.ch.Poller;

public class SelectPollerSocket {
    public static void main(String[] args) throws Exception {
        var task = new FutureTask<Void>(() -> {
            exerciseSockets();
            return null;
        });
        Thread.startVirtualThread(task);
        task.get(45, TimeUnit.SECONDS);
    }

    private static void exerciseSockets() throws Exception {
        var loopback = InetAddress.getLoopbackAddress();
        try (var listener = new ServerSocket(0, 1, loopback);
             var peer = new Socket(loopback, listener.getLocalPort());
             var socket = listener.accept()) {
            var input = socket.getInputStream();
            socket.setSoTimeout(50);
            try {
                input.read();
                throw new AssertionError("Expected read to time out");
            } catch (SocketTimeoutException expected) { }

            socket.setSoTimeout(0);
            var read = new FutureTask<Integer>(() -> input.read());
            awaitPoll(Thread.startVirtualThread(read));
            peer.getOutputStream().write(42);
            if (read.get() != 42)
                throw new AssertionError("Unexpected byte");

            var close = new FutureTask<Void>(() -> {
                try {
                    input.read();
                    throw new AssertionError("Expected asynchronous close");
                } catch (SocketException expected) { }
                return null;
            });
            awaitPoll(Thread.startVirtualThread(close));
            socket.close();
            close.get();
        }
    }

    private static void awaitPoll(Thread thread) throws InterruptedException {
        while (Poller.blockedThreads().noneMatch(t -> t == thread)) {
            if (!thread.isAlive())
                throw new AssertionError("Reader exited before polling");
            Thread.sleep(1);
        }
    }
}
