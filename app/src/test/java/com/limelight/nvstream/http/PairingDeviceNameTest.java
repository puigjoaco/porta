package com.limelight.nvstream.http;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import android.content.Context;
import android.os.Build;
import android.provider.Settings;
import com.limelight.utils.ClientDeviceName;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.List;
import okhttp3.*;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
public class PairingDeviceNameTest {
    @Test public void deviceNamePrefersSystemSettingAndFallsBackToModel() {
        Context context = RuntimeEnvironment.getApplication();
        Settings.Global.putString(context.getContentResolver(), Settings.Global.DEVICE_NAME, "  S26 Ultra  ");
        assertEquals("S26 Ultra", ClientDeviceName.read(context));
        Settings.Global.putString(context.getContentResolver(), Settings.Global.DEVICE_NAME, " \n ");
        assertEquals(Build.MODEL.trim(), ClientDeviceName.read(context));
        Settings.Global.putString(context.getContentResolver(), Settings.Global.DEVICE_NAME, null);
        assertEquals(Build.MODEL.trim(), ClientDeviceName.read(context));
    }

    @Test @Config(sdk = 23)
    public void olderAndroidUsesModel() {
        assertEquals(Build.MODEL.trim(), ClientDeviceName.read(RuntimeEnvironment.getApplication()));
    }

    @Test public void nameIsTrimmedBoundedAndDoesNotSplitSupplementaryCharacters() {
        String emoji = new String(Character.toChars(0x1F4F1));
        String value = ClientDeviceName.normalize("  " + emoji.repeat(80) + "  ", "model");
        assertEquals(emoji.repeat(64), value);
        assertEquals("Model", ClientDeviceName.normalize("   ", " Model "));
        assertEquals("Android", ClientDeviceName.normalize(null, "  "));
    }

    @Test public void bothPairingRequestsEncodeNameAndPreserveIdentityAndCertificate() throws Exception {
        X509Certificate cert = mock(X509Certificate.class);
        NvHTTP http = new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", 47989),
                47984, "existing-unique-id", cert, mock(LimelightCryptoProvider.class));
        String originalUniqueId = ReflectionHelpers.getField(http, "uniqueId");
        http.setDeviceName("  S26 Ultra & cámara + #1  ");
        List<HttpUrl> urls = new ArrayList<>();
        OkHttpClient original = ReflectionHelpers.getField(http, "httpClientLongConnectTimeout");
        OkHttpClient intercepted = original.newBuilder().addInterceptor(chain -> {
            urls.add(chain.request().url());
            return new Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1)
                    .code(200).message("OK")
                    .body(ResponseBody.create("<root><paired>1</paired></root>", MediaType.get("text/xml")))
                    .build();
        }).build();
        ReflectionHelpers.setField(http, "httpClientLongConnectTimeout", intercepted);
        http.executePairingCommand("phrase=getservercert", true);
        http.executePairingChallenge();
        assertEquals(2, urls.size());
        for (HttpUrl url : urls) {
            assertEquals("S26 Ultra & cámara + #1", url.queryParameter("devicename"));
            assertEquals(originalUniqueId, url.queryParameter("uniqueid"));
            assertEquals(1, url.queryParameterValues("devicename").size());
            assertEquals("1", url.queryParameter("updateState"));
        }
        assertSame(cert, ReflectionHelpers.getField(http, "serverCert"));
        assertEquals(originalUniqueId, ReflectionHelpers.getField(http, "uniqueId"));
    }
}
