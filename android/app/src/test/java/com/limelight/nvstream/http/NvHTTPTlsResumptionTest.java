package com.limelight.nvstream.http;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.math.BigInteger;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.SecureRandom;
import java.security.cert.X509Certificate;
import java.util.Date;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicInteger;

import javax.net.ssl.KeyManagerFactory;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;
import javax.net.ssl.TrustManager;
import javax.net.ssl.SSLEngine;
import javax.net.ssl.X509ExtendedTrustManager;

import org.bouncycastle.asn1.x500.X500Name;
import org.bouncycastle.asn1.x509.SubjectPublicKeyInfo;
import org.bouncycastle.cert.X509v3CertificateBuilder;
import org.bouncycastle.cert.jcajce.JcaX509CertificateConverter;
import org.bouncycastle.operator.jcajce.JcaContentSignerBuilder;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

/**
 * Porta/Sunshine hosts before the host fix require a client certificate without an
 * OpenSSL session ID context, so they abort any TLS resumption with an
 * internal_error alert. The client must never offer an earlier session, even
 * though its SSLSocketFactory is shared across requests and NvHTTP instances.
 */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
public class NvHTTPTlsResumptionTest {

    private static final String APP_LIST = "<root status_code=\"200\"><App><AppTitle>Desktop</AppTitle>"
            + "<ID>881448767</ID><IsHdrSupported>1</IsHdrSupported></App></root>";

    @Before
    public void setUp() {
        NvHTTP.clearCachesForTesting();
    }

    private static final class Identity {
        final KeyPair keyPair;
        final X509Certificate certificate;

        Identity(String cn) throws Exception {
            KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA");
            generator.initialize(2048);
            keyPair = generator.generateKeyPair();
            X500Name name = new X500Name("CN=" + cn);
            Date now = new Date();
            X509v3CertificateBuilder builder = new X509v3CertificateBuilder(name,
                    BigInteger.valueOf(new SecureRandom().nextInt(Integer.MAX_VALUE)),
                    new Date(now.getTime() - 60_000), new Date(now.getTime() + 86_400_000L), name,
                    SubjectPublicKeyInfo.getInstance(keyPair.getPublic().getEncoded()));
            certificate = new JcaX509CertificateConverter().getCertificate(
                    builder.build(new JcaContentSignerBuilder("SHA256withRSA").build(keyPair.getPrivate())));
        }
    }

    /**
     * mTLS host that behaves like an affected Porta host: TLS 1.2, client certificate
     * required, every response closes its connection, and a resumed handshake is
     * dropped instead of answered.
     */
    private static final class ResumptionRejectingHost implements AutoCloseable {
        final ServerSocket server;
        final AtomicInteger fullHandshakes = new AtomicInteger();
        final AtomicInteger resumptionAttempts = new AtomicInteger();
        final List<byte[]> sessionIds = new CopyOnWriteArrayList<>();
        final List<String> serverErrors = new CopyOnWriteArrayList<>();

        ResumptionRejectingHost(Identity host) throws Exception {
            KeyStore keyStore = KeyStore.getInstance(KeyStore.getDefaultType());
            keyStore.load(null, null);
            keyStore.setKeyEntry("host", host.keyPair.getPrivate(), new char[0], new X509Certificate[] { host.certificate });
            KeyManagerFactory kmf = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm());
            kmf.init(keyStore, new char[0]);
            // Like the host, accept any client certificate in the handshake.
            TrustManager acceptAnyClient = new X509ExtendedTrustManager() {
                public void checkClientTrusted(X509Certificate[] chain, String authType) {}
                public void checkServerTrusted(X509Certificate[] chain, String authType) {}
                public void checkClientTrusted(X509Certificate[] chain, String authType, Socket socket) {}
                public void checkServerTrusted(X509Certificate[] chain, String authType, Socket socket) {}
                public void checkClientTrusted(X509Certificate[] chain, String authType, SSLEngine engine) {}
                public void checkServerTrusted(X509Certificate[] chain, String authType, SSLEngine engine) {}
                public X509Certificate[] getAcceptedIssuers() { return new X509Certificate[0]; }
            };
            SSLContext context = SSLContext.getInstance("TLS");
            context.init(kmf.getKeyManagers(), new TrustManager[] { acceptAnyClient }, new SecureRandom());
            SSLSocketFactory tls = context.getSocketFactory();
            server = new ServerSocket(0, 50, InetAddress.getByName("127.0.0.1"));
            Thread acceptor = new Thread(() -> {
                try {
                    while (true) {
                        Socket plain = server.accept();
                        // Layering with an explicit peer name keeps Conscrypt from
                        // reflecting into InetAddress, which the test JVM forbids.
                        SSLSocket socket = (SSLSocket) tls.createSocket(plain, "127.0.0.1", plain.getPort(), true);
                        socket.setUseClientMode(false);
                        socket.setEnabledProtocols(new String[] { "TLSv1.2" });
                        socket.setNeedClientAuth(true);
                        Thread worker = new Thread(() -> serve(socket));
                        worker.setDaemon(true);
                        worker.start();
                    }
                } catch (IOException ignored) {
                }
            });
            acceptor.setDaemon(true);
            acceptor.start();
        }

        private boolean seen(byte[] id) {
            for (byte[] known : sessionIds) {
                if (java.util.Arrays.equals(known, id)) return true;
            }
            return false;
        }

        private void serve(SSLSocket socket) {
            try (SSLSocket s = socket) {
                s.startHandshake();
                byte[] id = s.getSession().getId();
                if (id != null && id.length > 0 && seen(id)) {
                    // The affected host sends an internal_error alert here.
                    resumptionAttempts.incrementAndGet();
                    return;
                }
                sessionIds.add(id);
                fullHandshakes.incrementAndGet();
                InputStream in = s.getInputStream();
                OutputStream out = s.getOutputStream();
                StringBuilder header = new StringBuilder();
                int c;
                while (!header.toString().endsWith("\r\n\r\n") && (c = in.read()) != -1) header.append((char) c);
                byte[] body = APP_LIST.getBytes(StandardCharsets.UTF_8);
                out.write(("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + body.length + "\r\n\r\n")
                        .getBytes(StandardCharsets.US_ASCII));
                out.write(body);
                out.flush();
            } catch (IOException e) {
                serverErrors.add(e.toString());
            }
        }

        @Override
        public void close() throws IOException {
            server.close();
        }
    }

    @Test
    public void newConnectionsNeverOfferAPreviousTlsSession() throws Exception {
        Identity host = new Identity("PortaTestHost");
        Identity client = new Identity("NVIDIA GameStream Client");
        LimelightCryptoProvider crypto = mock(LimelightCryptoProvider.class);
        when(crypto.getClientCertificate()).thenReturn(client.certificate);
        when(crypto.getClientPrivateKey()).thenReturn(client.keyPair.getPrivate());

        try (ResumptionRejectingHost server = new ResumptionRejectingHost(host)) {
            int port = server.server.getLocalPort();
            // The computer list and the stream activity each own an NvHTTP for the
            // same paired host; both share the cached pinned SSLSocketFactory.
            NvHTTP list = new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", 47989), port,
                    "test-client", host.certificate, crypto);
            NvHTTP stream = new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", 47989), port,
                    "test-client", host.certificate, crypto);
            assertSame(list.getSslSocketFactoryForTesting(), stream.getSslSocketFactoryForTesting());

            try {
                assertEquals(APP_LIST, list.getAppListRaw());
            } catch (IOException e) {
                throw new AssertionError("first request failed; host saw " + server.serverErrors, e);
            }
            // Second connection in the same process: this is where the host alerted.
            assertEquals(APP_LIST, stream.getAppListRaw());
            assertEquals(APP_LIST, stream.getAppListRaw());

            assertEquals("no request may offer an earlier session", 0, server.resumptionAttempts.get());
            assertEquals(3, server.fullHandshakes.get());
        }
    }
}
