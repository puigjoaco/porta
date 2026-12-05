package com.limelight.nvstream.http;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import java.io.IOException;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.LinkedList;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

import javax.net.ssl.SSLSocketFactory;

import okhttp3.ConnectionPool;
import okhttp3.Interceptor;
import okhttp3.MediaType;
import okhttp3.OkHttpClient;
import okhttp3.Protocol;
import okhttp3.Response;
import okhttp3.ResponseBody;

import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
public class NvHTTPWireOptimizationTest {

    @Before
    public void setUp() {
        NvHTTP.clearCachesForTesting();
    }

    private NvHTTP newHttp(X509Certificate serverCert, LimelightCryptoProvider crypto) throws IOException {
        return new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", 47989), 47984,
                "test-client", serverCert, crypto);
    }

    private void intercept(NvHTTP http, String field, Interceptor interceptor) {
        OkHttpClient original = ReflectionHelpers.getField(http, field);
        OkHttpClient client = original.newBuilder().addInterceptor(interceptor).build();
        ReflectionHelpers.setField(http, field, client);
    }

    @Test
    public void connectionPoolAndPinnedSslSocketFactoryAreSharedAcrossInstances() throws Exception {
        X509Certificate serverCert = mock(X509Certificate.class);
        when(serverCert.getEncoded()).thenReturn(new byte[]{1, 2, 3, 4});
        X509Certificate clientCert = mock(X509Certificate.class);
        when(clientCert.getEncoded()).thenReturn(new byte[]{5, 6, 7, 8});
        PrivateKey clientKey = mock(PrivateKey.class);
        LimelightCryptoProvider crypto = mock(LimelightCryptoProvider.class);
        when(crypto.getClientCertificate()).thenReturn(clientCert);
        when(crypto.getClientPrivateKey()).thenReturn(clientKey);

        NvHTTP first = newHttp(serverCert, crypto);
        NvHTTP second = newHttp(serverCert, crypto);

        ConnectionPool pool1 = first.getConnectionPoolForTesting();
        ConnectionPool pool2 = second.getConnectionPoolForTesting();
        assertNotNull(pool1);
        assertSame("ConnectionPool must be shared across NvHTTP instances", pool1, pool2);

        SSLSocketFactory sf1 = first.getSslSocketFactoryForTesting();
        SSLSocketFactory sf2 = second.getSslSocketFactoryForTesting();
        assertNotNull(sf1);
        assertSame("Pinned SSLSocketFactory must be cached and reused for TLS session resumption", sf1, sf2);
    }

    @Test
    public void rePairingWithNewHostCertificatePinsTheNewCertificate() throws Exception {
        X509Certificate oldCert = mock(X509Certificate.class);
        when(oldCert.getEncoded()).thenReturn(new byte[]{1, 2, 3, 4});
        X509Certificate newCert = mock(X509Certificate.class);
        when(newCert.getEncoded()).thenReturn(new byte[]{9, 9, 9, 9});
        X509Certificate clientCert = mock(X509Certificate.class);
        when(clientCert.getEncoded()).thenReturn(new byte[]{5, 6, 7, 8});
        LimelightCryptoProvider crypto = mock(LimelightCryptoProvider.class);
        when(crypto.getClientCertificate()).thenReturn(clientCert);
        when(crypto.getClientPrivateKey()).thenReturn(mock(PrivateKey.class));

        NvHTTP pairing = newHttp(oldCert, crypto);
        SSLSocketFactory oldFactory = pairing.getSslSocketFactoryForTesting();
        pairing.setServerCert(newCert);
        SSLSocketFactory newFactory = pairing.getSslSocketFactoryForTesting();
        assertNotSame("A changed host certificate must not reuse the old pin", oldFactory, newFactory);
        assertSame(newFactory, newHttp(newCert, crypto).getSslSocketFactoryForTesting());
        assertSame(oldFactory, newHttp(oldCert, crypto).getSslSocketFactoryForTesting());
    }

    @Test
    public void serverInfoAndAppListCacheEtagAndReturnBodyOn304() throws Exception {
        final String serverInfoXmlV1 = "<root status_code=\"200\"><hostname>porta-host</hostname>"
                + "<appversion>7.1.431.-1</appversion><state>SUNSHINE_SERVER_FREE</state>"
                + "<currentgame>0</currentgame><PairStatus>1</PairStatus></root>";
        final String serverInfoXmlV2 = "<root status_code=\"200\"><hostname>porta-host</hostname>"
                + "<appversion>7.1.431.-1</appversion><state>SUNSHINE_SERVER_BUSY</state>"
                + "<currentgame>42</currentgame><PairStatus>1</PairStatus></root>";
        final String appListXml = "<root status_code=\"200\"><App><AppTitle>Desktop</AppTitle>"
                + "<ID>1</ID><IsHdrSupported>1</IsHdrSupported></App></root>";

        AtomicReference<String> currentServerEtag = new AtomicReference<>("\"etag-si-1\"");
        AtomicReference<String> currentServerXml = new AtomicReference<>(serverInfoXmlV1);
        AtomicInteger serverInfo304Count = new AtomicInteger();
        AtomicInteger appList304Count = new AtomicInteger();

        Interceptor mockHost = chain -> {
            String path = chain.request().url().encodedPath();
            String ifNoneMatch = chain.request().header("If-None-Match");
            if ("/serverinfo".equals(path)) {
                if (currentServerEtag.get().equals(ifNoneMatch)) {
                    serverInfo304Count.incrementAndGet();
                    return new Response.Builder()
                            .request(chain.request())
                            .protocol(Protocol.HTTP_1_1)
                            .code(304)
                            .message("Not Modified")
                            .header("ETag", currentServerEtag.get())
                            .body(ResponseBody.create("", null))
                            .build();
                }
                return new Response.Builder()
                        .request(chain.request())
                        .protocol(Protocol.HTTP_1_1)
                        .code(200)
                        .message("OK")
                        .header("ETag", currentServerEtag.get())
                        .body(ResponseBody.create(currentServerXml.get(), MediaType.get("text/xml")))
                        .build();
            } else if ("/applist".equals(path)) {
                if ("\"etag-al-1\"".equals(ifNoneMatch)) {
                    appList304Count.incrementAndGet();
                    return new Response.Builder()
                            .request(chain.request())
                            .protocol(Protocol.HTTP_1_1)
                            .code(304)
                            .message("Not Modified")
                            .header("ETag", "\"etag-al-1\"")
                            .body(ResponseBody.create("", null))
                            .build();
                }
                return new Response.Builder()
                        .request(chain.request())
                        .protocol(Protocol.HTTP_1_1)
                        .code(200)
                        .message("OK")
                        .header("ETag", "\"etag-al-1\"")
                        .body(ResponseBody.create(appListXml, MediaType.get("text/xml")))
                        .build();
            }
            throw new IOException("Unexpected path: " + path);
        };

        // First NvHTTP instance populates cache with ETag
        NvHTTP http1 = newHttp(null, mock(LimelightCryptoProvider.class));
        intercept(http1, "httpClientLongConnectTimeout", mockHost);
        assertEquals(serverInfoXmlV1, http1.getServerInfo(true));
        assertEquals(0, serverInfo304Count.get());

        // Second NvHTTP instance (simulating next poll tick) sends If-None-Match and gets 304
        NvHTTP http2 = newHttp(null, mock(LimelightCryptoProvider.class));
        intercept(http2, "httpClientLongConnectTimeout", mockHost);
        assertEquals(serverInfoXmlV1, http2.getServerInfo(true));
        assertEquals(1, serverInfo304Count.get());

        // When host state changes (new ETag), client receives 200 with updated XML and updates cache
        currentServerEtag.set("\"etag-si-2\"");
        currentServerXml.set(serverInfoXmlV2);
        assertEquals(serverInfoXmlV2, http2.getServerInfo(true));
        assertEquals(1, serverInfo304Count.get());
        assertEquals(serverInfoXmlV2, http2.getServerInfo(true));
        assertEquals(2, serverInfo304Count.get());

        // AppList also caches ETag and transparently serves cached XML on 304
        LinkedList<NvApp> apps1 = http2.getAppList();
        assertEquals(1, apps1.size());
        assertEquals("Desktop", apps1.get(0).getAppName());
        assertEquals(0, appList304Count.get());

        LinkedList<NvApp> apps2 = http2.getAppList();
        assertEquals(1, apps2.size());
        assertEquals("Desktop", apps2.get(0).getAppName());
        assertEquals(1, appList304Count.get());
    }

    /** Plain HTTP/1.1 host that keeps connections open; optionally goes silent on a reused one. */
    private static final class KeepAliveHost implements AutoCloseable {
        final java.net.ServerSocket server = new java.net.ServerSocket(0, 50, java.net.InetAddress.getByName("127.0.0.1"));
        final AtomicInteger connections = new AtomicInteger();
        final String body;
        final boolean silentOnReuse;
        final java.util.List<java.net.Socket> sockets = new java.util.concurrent.CopyOnWriteArrayList<>();

        KeepAliveHost(String state, boolean silentOnReuse) throws IOException {
            this.body = "<root status_code=\"200\"><hostname>h</hostname><appversion>7.1.431.-1</appversion>"
                    + "<state>" + state + "</state><PairStatus>0</PairStatus></root>";
            this.silentOnReuse = silentOnReuse;
            Thread acceptor = new Thread(() -> {
                try {
                    while (true) {
                        java.net.Socket socket = server.accept();
                        sockets.add(socket);
                        connections.incrementAndGet();
                        new Thread(() -> serve(socket)).start();
                    }
                } catch (IOException ignored) {
                }
            });
            acceptor.setDaemon(true);
            acceptor.start();
        }

        private void serve(java.net.Socket socket) {
            try (java.io.InputStream in = socket.getInputStream(); java.io.OutputStream out = socket.getOutputStream()) {
                int requests = 0;
                while (true) {
                    StringBuilder header = new StringBuilder();
                    int c;
                    while (!header.toString().endsWith("\r\n\r\n") && (c = in.read()) != -1) header.append((char) c);
                    if (!header.toString().endsWith("\r\n\r\n")) return;
                    if (++requests > 1 && silentOnReuse) {
                        Thread.sleep(30000); // The path died silently: no answer, no FIN, no RST.
                        return;
                    }
                    byte[] bytes = body.getBytes(java.nio.charset.StandardCharsets.UTF_8);
                    out.write(("HTTP/1.1 200 OK\r\nContent-Length: " + bytes.length + "\r\n\r\n").getBytes(java.nio.charset.StandardCharsets.US_ASCII));
                    out.write(bytes);
                    out.flush();
                }
            } catch (IOException | InterruptedException ignored) {
            }
        }

        NvHTTP client() throws IOException {
            return new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", server.getLocalPort()), 0,
                    "test-client", null, mock(LimelightCryptoProvider.class));
        }

        @Override
        public void close() throws IOException {
            server.close();
            for (java.net.Socket socket : sockets) socket.close();
        }
    }

    @Test
    public void silentlyDroppedReusedConnectionFailsWithinTheConnectTimeout() throws Exception {
        try (KeepAliveHost host = new KeepAliveHost("SUNSHINE_SERVER_FREE", true)) {
            host.client().getServerInfo(true); // Identifies a non-GFE host (not pooled yet).
            host.client().getServerInfo(true); // Pooled connection.
            assertEquals(2, host.connections.get());

            long start = System.nanoTime();
            try {
                host.client().getServerInfo(true); // Reuses the pooled connection, which is now dead.
                fail("expected a timeout");
            } catch (IOException expected) {
            }
            long elapsedMs = TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - start);
            assertEquals("must reuse the pooled connection", 2, host.connections.get());
            // A fresh connect over a dead path failed at the 5 s connect timeout;
            // the 7 s read timeout must not apply to the reused connection.
            assertTrue("failed after " + elapsedMs + " ms", elapsedMs >= NvHTTP.LONG_CONNECTION_TIMEOUT - 500
                    && elapsedMs < NvHTTP.READ_TIMEOUT - 500);
        }
    }

    @Test
    public void gfeHostsNeverGetPersistentConnections() throws Exception {
        try (KeepAliveHost host = new KeepAliveHost("MJOLNIR_STATE_FREE", false)) {
            for (int i = 0; i < 3; i++) {
                host.client().getServerInfo(true);
            }
            assertEquals("one connection per request, as before", 3, host.connections.get());
        }
    }
}
