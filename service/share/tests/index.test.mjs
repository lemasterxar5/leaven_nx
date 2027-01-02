// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// node --test service/share/tests/index.test.mjs: the service with a GitHub
// that only writes down what it is asked.

import assert from "node:assert/strict";
import { beforeEach, test } from "node:test";

import worker, { issueOf, profileOf } from "../src/index.js";

const good = {
    format: 1, game: "01007EF00011E000", name: "Breath of the Wild™", version: "0.1.5", settings: "enabled=true flow=2",
    docked: true, real: 300, made: 300, cost_us: 7512, gpu_mhz: 768,
};
const text = JSON.stringify(good);

let store, recent, opened, burst, down, env;

beforeEach(() => {
    store = new Map();
    recent = [];
    opened = [];
    burst = 1000;
    down = false;
    env = {
        GITHUB_TOKEN: "key",
        REPOSITORY: "o/r",
        COUNTS: { get: async (key) => store.get(key) ?? null, put: async (key, value) => store.set(key, value) },
        BURST: { limit: async () => ({ success: burst-- > 0 }) },
    };
    globalThis.fetch = async (url, options) => {
        assert.equal(options.headers.authorization, "Bearer key");
        if (down) {
            return new Response("", { status: 503 });
        }
        if (options.method !== "POST") {
            return new Response(JSON.stringify(recent));
        }
        assert.equal(url, "https://api.github.com/repos/o/r/issues");
        opened.push(JSON.parse(options.body));
        return new Response("{}", { status: 201 });
    };
});

async function send(body, { from = "192.0.2.1", path = "/share", method = "POST" } = {}) {
    const headers = { "cf-connecting-ip": from, "content-length": String(Buffer.byteLength(body)) };
    const request = new Request(`https://share.example${path}`, { method, headers, body: method === "POST" ? body : undefined });
    return (await worker.fetch(request, env)).status;
}

test("a profile becomes an issue", async () => {
    assert.equal(await send(text), 201);
    assert.equal(opened.length, 1);
    assert.equal(opened[0].title, "Profile: Breath of the Wild™");
    assert.deepEqual(opened[0].labels, ["profile"]);
    const { format, ...kept } = good;
    assert.deepEqual(JSON.parse(opened[0].body.match(/^```json\n(.*)\n```$/m)[1]), kept);
});

test("what is not a profile goes no further", async () => {
    const wrong = [{ format: 2 }, { game: "0100" }, { game: 5 }, { game: undefined }, { settings: "a=b;c" }, { settings: "" },
        { settings: "a=b ".repeat(600) }, { real: 0 }, { real: 1.5 }, { docked: 1 }, { version: "1;2" }, { name: 3 }, { gpu_mhz: -1 }];
    for (const body of ["", "{", "null", "[]", "7", ...wrong.map((other) => JSON.stringify({ ...good, ...other }))]) {
        assert.equal(await send(body), 400, body);
    }
    assert.equal(await send("x".repeat(5000)), 400);
    assert.equal(await send(text, { path: "/" }), 404);
    assert.equal(await send(text, { method: "GET" }), 404);
    assert.equal(opened.length, 0);
});

test("a name cannot write on GitHub", () => {
    const issue = issueOf(profileOf(JSON.stringify({ ...good, name: "a @someone `b`\n```\n# [c](http://d) <e> スプラ" })));
    assert.ok(!/[@`<>\[\]#\n]/.test(issue.title), issue.title);
    assert.equal(issue.body.match(/```/g).length, 2);
});

test("not too many", async () => {
    for (let time = 0; time < 10; ++time) {
        assert.equal(await send(text), 201);
    }
    assert.equal(await send(text), 429);
    assert.equal(await send(text, { from: "192.0.2.2" }), 201);
    assert.ok(![...store.keys()].some((key) => key.includes("192.0.2")), "the address is not kept");

    recent = Array(100).fill({ created_at: new Date().toISOString() });
    assert.equal(await send(text, { from: "192.0.2.3" }), 429);
    recent = Array(100).fill({ created_at: "2026-01-01T00:00:00Z" });
    assert.equal(await send(text, { from: "192.0.2.3" }), 201);
    burst = 0;
    assert.equal(await send(text, { from: "192.0.2.4" }), 429);
});

test("without GitHub, or without its key", async () => {
    down = true;
    assert.equal(await send(text), 502);
    env.GITHUB_TOKEN = "";
    assert.equal(await send(text), 502);
    assert.equal(opened.length, 0);
});
