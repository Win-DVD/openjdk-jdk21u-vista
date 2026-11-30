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
package sun.nio.ch;

import java.io.FileDescriptor;
import java.io.IOException;
import java.io.UncheckedIOException;
import java.nio.channels.SelectionKey;
import java.nio.channels.Selector;
import java.nio.channels.spi.AbstractSelectableChannel;
import java.nio.channels.spi.SelectorProvider;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ConcurrentHashMap;

/** A one-shot socket poller for Windows versions without wepoll support. */
final class SelectPoller extends Poller {
    private final Selector selector;
    private final ConcurrentHashMap<Integer, Registration> registrations = new ConcurrentHashMap<>();

    SelectPoller(boolean read) throws IOException {
        super(read);
        selector = new WindowsSelectorImpl(DefaultSelectorProvider.get());
    }

    @Override
    void implRegister(int fdVal) throws IOException {
        var channel = new Registration(selector.provider(), fdVal);
        channel.configureBlocking(false);
        channel.register(selector, reading() ? SelectionKey.OP_READ : SelectionKey.OP_WRITE);
        registrations.put(fdVal, channel);
        selector.wakeup();
    }

    @Override
    void implDeregister(int fdVal, boolean polled) {
        var channel = registrations.remove(fdVal);
        try {
            channel.close();
        } catch (IOException e) {
            throw new UncheckedIOException(e);
        }
        selector.wakeup();
        // The socket owner may close and reuse the handle as soon as we return.
        channel.released.join();
    }

    @Override
    int poll(int timeout) throws IOException {
        int count = timeout == 0 ? selector.selectNow() : selector.select(Math.max(timeout, 0));
        var iterator = selector.selectedKeys().iterator();
        while (iterator.hasNext()) {
            var key = iterator.next();
            iterator.remove();
            var channel = (Registration) key.channel();
            // Disarm the one-shot registration before waking its owner.
            channel.close();
            polled(channel.getFDVal());
        }
        return count;
    }

    /** Non-owning view of a socket already in non-blocking mode. */
    private static final class Registration extends AbstractSelectableChannel implements SelChImpl {
        private final int fdVal;
        private final FileDescriptor fd;
        private final CompletableFuture<Void> released = new CompletableFuture<>();

        Registration(SelectorProvider provider, int fdVal) {
            super(provider);
            this.fdVal = fdVal;
            this.fd = IOUtil.newFD(fdVal);
        }

        @Override
        public int getFDVal() {
            return fdVal;
        }

        @Override
        public FileDescriptor getFD() {
            return fd;
        }

        @Override
        public int validOps() {
            return SelectionKey.OP_READ | SelectionKey.OP_WRITE;
        }


        @Override
        public int translateInterestOps(int ops) {
            int events = 0;
            if ((ops & SelectionKey.OP_READ) != 0)
                events |= Net.POLLIN;
            if ((ops & SelectionKey.OP_WRITE) != 0)
                events |= Net.POLLOUT;
            return events;
        }

        @Override
        public boolean translateAndSetReadyOps(int ops, SelectionKeyImpl key) {
            return translateReadyOps(ops, 0, key);
        }

        @Override
        public boolean translateAndUpdateReadyOps(int ops, SelectionKeyImpl key) {
            return translateReadyOps(ops, key.nioReadyOps(), key);
        }

        private boolean translateReadyOps(int ops, int ready, SelectionKeyImpl key) {
            int previous = key.nioReadyOps();
            if ((ops & translateInterestOps(key.nioInterestOps())) != 0)
                ready |= key.nioInterestOps();
            key.nioReadyOps(ready);
            return (ready & ~previous) != 0;
        }

        @Override
        protected void implConfigureBlocking(boolean block) { }

        @Override
        protected void implCloseSelectableChannel() { }

        @Override
        public void kill() {
            released.complete(null);
        }

    }
}
