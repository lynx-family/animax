// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.loader;

import android.os.OperationCanceledException;
import android.os.SystemClock;
import android.util.Base64;
import androidx.annotation.RestrictTo;
import com.lynx.animax.monitor.AnimaXMonitorUtil;
import com.lynx.animax.service.IAnimaXMonitorService.ResourceLoadReporter;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.CancellationException;
import java.util.concurrent.ConcurrentHashMap;

@RestrictTo(RestrictTo.Scope.LIBRARY_GROUP)
public final class AnimaXResourceLoadInfo {
  // Matches UriInfo::ContentType in the player.
  private static final String[] TYPES = {"json", "zip", "font", "image", "video", "audio"};

  // Sources a host may report. Anything else is reported as unknown.
  private static final List<String> CACHE_SOURCES =
      Arrays.asList("disk_cache", "offline", "builtin", "network");

  private final ResourceLoadReporter mReporter;
  private volatile String mSource = AnimaXMonitorUtil.SRC_URL_UNKNOWN;

  public AnimaXResourceLoadInfo(ResourceLoadReporter reporter) {
    mReporter = reporter;
  }

  public void setSource(String source) {
    mSource = source;
  }

  void load(IAnimaXLoader loader, AnimaXLoaderRequest request,
      AnimaXLoaderCompletionHandler completion, int contentType) {
    final String url = request.getUri();
    final String source =
        AnimaXMonitorUtil.clearUrlQuery(contentType == 0 || contentType == 1 ? url : mSource);
    // Filled by the Lynx adapter, which cannot call the setters of older SDK versions.
    Map<AnimaXLoaderResponse<?>, Map<String, Object>> results = new ConcurrentHashMap<>();
    final long startTime = SystemClock.elapsedRealtime();
    completion.setResourceLoadObserver(response -> {
      Object data = response == null ? null : response.getData();
      boolean success = (data instanceof byte[] && ((byte[]) data).length > 0)
          || (data instanceof String && !((String) data).isEmpty())
          || data instanceof IAnimaXCloseableBitmapReference;
      boolean cancelled =
          data instanceof CancellationException || data instanceof OperationCanceledException;
      Map<String, Object> event = new HashMap<>();
      event.put("request_id", UUID.randomUUID().toString());
      event.put("phase", "consume");
      event.put("resource_type",
          contentType >= 0 && contentType < TYPES.length ? TYPES[contentType] : "unknown");
      event.put("resource_url_hash", urlHash(url));
      event.put("status", success ? "success" : cancelled ? "cancelled" : "failed");
      event.put("cache_source", "unknown");
      if (success) {
        Map<String, Object> result = results.get(response);
        Object hostSource =
            result != null ? result.get("cache_source") : completion.getCacheSource();
        if (hostSource != null) {
          boolean fromMemory = result != null ? Boolean.TRUE.equals(result.get("from_memory"))
                                              : completion.isFromMemory();
          boolean reused = result != null ? Boolean.TRUE.equals(result.get("request_reused"))
                                          : completion.isRequestReused();
          event.put("cache_source", cacheSource(hostSource));
          event.put("from_memory", fromMemory ? 1 : 0);
          event.put("request_reused", reused ? 1 : 0);
        }
      }
      event.put("duration_ms", completion.getCompleteTime() - startTime);
      event.put(AnimaXMonitorUtil.KEY_SRC_URL, source);
      mReporter.reportResourceLoad(event);
    });
    loader.loadWithResponseInfo(request, completion, results);
  }

  private static String cacheSource(Object source) {
    return CACHE_SOURCES.contains(source) ? (String) source : "unknown";
  }

  private static String urlHash(String url) {
    if (url.isEmpty()) {
      return "";
    }
    try {
      byte[] bytes =
          MessageDigest.getInstance("SHA-256").digest(url.getBytes(StandardCharsets.UTF_8));
      return Base64.encodeToString(bytes, Base64.NO_WRAP);
    } catch (NoSuchAlgorithmException e) {
      throw new AssertionError(e);
    }
  }
}
