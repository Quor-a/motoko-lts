package dev.motoko.lts;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/** A message plus lightweight persistence. One operator thread, intentionally. */
public final class ChatMessage {
    public long id;
    public String role; // user | assistant | tool
    public String content;
    public String thinking;
    public long thinkMs;
    public transient long thinkStartedAt;
    public long time;
    public boolean error;
    /** Tool output retained for the next model turn, not rendered twice. */
    public boolean hidden;
    /** Files attached to this message, or files returned by a tool. */
    public java.util.List<Attachment> attachments = new java.util.ArrayList<>();
    /** Tool identity for compact tool cards. */
    public String toolName;
    public String toolCallId;
    /** Raw tool arguments, kept so the execution trace can show the actual command. */
    public String toolArgs;
    public int toolStep;
    public long toolElapsed;
    /** Raw OpenAI tool_calls JSON for an assistant turn that requested tools. */
    public String toolCalls;

    public ChatMessage() {}

    public ChatMessage(String role, String content) {
        this.id = System.currentTimeMillis() * 1000 + (int) (Math.random() * 1000);
        this.role = role;
        this.content = content;
        this.time = System.currentTimeMillis();
    }

    public JSONObject toJson() throws Exception {
        JSONObject o = new JSONObject();
        o.put("id", id); o.put("role", role); o.put("content", content);
        o.put("thinking", thinking == null ? "" : thinking);
        o.put("thinkMs", thinkMs);
        o.put("time", time); o.put("error", error); o.put("hidden", hidden);
        o.put("toolName", toolName == null ? "" : toolName);
        o.put("toolCallId", toolCallId == null ? "" : toolCallId);
        o.put("toolArgs", toolArgs == null ? "" : toolArgs);
        o.put("toolStep", toolStep);
        o.put("toolElapsed", toolElapsed);
        o.put("toolCalls", toolCalls == null ? "" : toolCalls);
        org.json.JSONArray aa = new org.json.JSONArray();
        if (attachments != null) for (Attachment a : attachments) if (a != null) aa.put(a.toJson());
        o.put("attachments", aa);
        return o;
    }

    public static ChatMessage from(JSONObject o) {
        ChatMessage m = new ChatMessage();
        m.id = o.optLong("id"); m.role = o.optString("role", "user");
        m.content = o.optString("content", ""); m.thinking = o.optString("thinking", "");
        m.thinkMs = o.optLong("thinkMs", 0);
        m.time = o.optLong("time"); m.error = o.optBoolean("error", false);
        m.hidden = o.optBoolean("hidden", false);
        m.toolName = o.optString("toolName", "");
        m.toolCallId = o.optString("toolCallId", "");
        m.toolArgs = o.optString("toolArgs", "");
        m.toolStep = o.optInt("toolStep", 0);
        m.toolElapsed = o.optLong("toolElapsed", 0);
        m.toolCalls = o.optString("toolCalls", "");
        org.json.JSONArray aa = o.optJSONArray("attachments");
        if (aa != null) for (int i = 0; i < aa.length(); i++) {
            try { m.attachments.add(Attachment.from(aa.getJSONObject(i))); } catch (Exception ignored) {}
        }
        return m;
    }
}
