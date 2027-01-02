// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// node --test service/share/tests/index.test.mjs: the service with a GitHub
// that only writes down what it is asked.

import assert from "node:assert/strict";
import { beforeEach, test } from "node:test";

import worker, { Recent, entryOf, issueOf, profileOf, withNew } from "../src/index.js";

const good = {
    format: 1, game: "01007EF00011E000", name: "Breath of the Wild™", version: "0.1.5", settings: "enabled=true flow=2",
    docked: true, real: 300, made: 300, cost_us: 7512, gpu_mhz: 768,
};
const text = JSON.stringify(good);

let store, recent, opened, burst, down, env, open, slow, files, asked, etag = 0;

beforeEach(() => {
    store = new Map();
    recent = [];
    opened = [];
    open = [];
    slow = false;
    files = {};
    const kept = new Map();
    const shared = new Recent({ storage: { get: async (key) => kept.get(key), put: async (key, value) => kept.set(key, structuredClone(value)) } });
    asked = [];
    ++etag;
    burst = 1000;
    down = false;
    env = {
        GITHUB_TOKEN: "key",
        REPOSITORY: "o/r",
        COUNTS: { get: async (key) => store.get(key) ?? null, put: async (key, value) => store.set(key, value) },
        BURST: { limit: async () => ({ success: burst-- > 0 }) },
        RECENT: { idFromName: (name) => name, get: () => ({ fetch: (url, options) => shared.fetch(new Request(url, options)) }) },
        LOOKS: { limit: async () => ({ success: burst-- > 0 }) },
    };
    globalThis.fetch = async (url, options) => {
        assert.equal(options.headers.authorization, "Bearer key");
        if (down) {
            return new Response("", { status: 503 });
        }
        if (options.method !== "POST") {
            const path = url.slice("https://api.github.com/repos/o/r/".length);
            const file = /^contents\/(.*)\?ref=community$/.exec(path);
            const text = file ? files[file[1]] : JSON.stringify(/state=open&creator=o&/.test(path) ? open : recent);
            if (text === undefined) {
                return new Response("{}", { status: 404 });
            }
            const tag = `"${etag} ${text.length}"`;
            const same = options.headers["if-none-match"] === tag;
            asked.push(`${file ? file[1] : path.split("?")[0]} ${same ? 304 : 200}`);
            return new Response(same ? null : text, { status: same ? 304 : 200, headers: { etag: tag } });
        }
        assert.equal(url, "https://api.github.com/repos/o/r/issues");
        opened.push(JSON.parse(options.body));
        const issue = { ...opened.at(-1), number: 7, created_at: "2027-01-02T03:04:05Z", labels: [{ name: "profile" }] };
        if (!slow) {
            open.unshift(issue);
        }
        return new Response(JSON.stringify(issue), { status: 201 });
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

const entry = { number: 3, game: good.game, name: "Breath of the Wild", date: "2027-01-01", version: "0.1.5", verified: "0.1.5", docked: true,
    real: 300, made: 300, cost_us: 7512, gpu_mhz: 768, settings: "enabled=true" };
const listOf = (...profiles) => JSON.stringify({ format: 1, old_before: "0.1.2", profiles });

async function look(path, from = "192.0.2.1") {
    const got = await worker.fetch(new Request(`https://share.example${path}`, { headers: { "cf-connecting-ip": from } }), env);
    return { status: got.status, body: await got.json() };
}

test("a profile is in the lists from the moment it is shared", async () => {
    files["index.json"] = listOf(entry, { ...entry, number: 4, game: "0100000000001000" });
    files[`games/${good.game}.json`] = listOf(entry);
    const before = await look(`/games/${good.game}.json`);
    assert.deepEqual([before.status, before.body.profiles.map((one) => one.number)], [200, [3]]);
    assert.equal(await send(text), 201);
    const after = await look(`/games/${good.game}.json`);
    const { format, ...kept } = good;
    assert.deepEqual(after.body, { format: 1, old_before: "0.1.2", profiles: [entry, { number: 7, date: "2027-01-02", verified: "", ...kept }] });
    assert.deepEqual((await look("/index.json")).body.profiles.map((one) => one.number), [3, 4, 7]);

    // The workflow puts it in, and then closes its issue: once, all the time.
    files[`games/${good.game}.json`] = JSON.stringify(after.body);
    assert.equal((await look(`/games/${good.game}.json`)).body.profiles.length, 2);
    open = [];
    assert.equal((await look(`/games/${good.game}.json`)).body.profiles.length, 2);
});

test("also while GitHub does not list it yet, and no longer than that", async (context) => {
    files[`games/${good.game}.json`] = listOf(entry);
    slow = true;
    assert.equal(await send(text), 201);
    const numbers = async (path) => (await look(path)).body.profiles.map((one) => one.number);
    assert.deepEqual(await numbers(`/games/${good.game}.json`), [3, 7]);
    assert.deepEqual(await numbers("/index.json"), [7]);
    assert.deepEqual(await numbers("/games/0100000000001000.json"), []);
    // In the list, or taken out of it, some minutes later.
    context.mock.timers.enable({ apis: ["Date"], now: Date.now() + 4 * 60 * 1000 });
    assert.deepEqual(await numbers(`/games/${good.game}.json`), [3]);
    context.mock.timers.reset();

    env.RECENT = undefined;
    assert.equal(await send(text), 201);
    assert.deepEqual(await numbers(`/games/${good.game}.json`), [3], "without the memory of it, GitHub's");
});

test("the first one of a game, and a game with none", async () => {
    assert.deepEqual(await look(`/games/${good.game}.json`), { status: 200, body: { format: 1, old_before: "", profiles: [] } });
    assert.equal(await send(text), 201);
    assert.deepEqual((await look(`/games/${good.game}.json`)).body.profiles.map((one) => one.number), [7]);
    assert.deepEqual((await look("/games/0100000000001000.json")).body.profiles, []);
});

test("what is not one, is out, or is there already does not go in", () => {
    const issue = { number: 9, created_at: "2027-01-02T00:00:00Z", labels: [{ name: "profile" }], body: issueOf(profileOf(text)).body };
    assert.equal(entryOf(issue).number, 9);
    assert.equal(entryOf({ ...issue, body: issue.body.replaceAll("\n", "\r\n") }).number, 9);
    assert.equal(entryOf({ ...issue, labels: [{ name: "profile" }, { name: "profile-remove" }] }), null);
    for (const body of [null, "", "no", "```json\n{\n```", "```json\nnull\n```", "```json\n[]\n```", "```json\n{\"game\":1}\n```"]) {
        assert.equal(entryOf({ ...issue, body }), null, body);
    }
    const sent = entryOf(issue);
    assert.equal(withNew(listOf({ ...entry, settings: good.settings }), [sent]).profiles.length, 1, "the same settings");
    assert.equal(withNew(listOf({ ...entry, settings: good.settings, docked: false }), [sent]).profiles.length, 2, "in the other mode");
    assert.deepEqual(withNew(listOf(), [{ ...sent, number: 10 }, sent, sent]).profiles, [sent], "the first of equal ones");
});

test("GitHub is asked only whether it changed, and its failures are told", async () => {
    files["index.json"] = listOf(entry);
    assert.equal((await look("/index.json")).status, 200);
    assert.equal((await look("/index.json")).body.profiles[0].number, 3);
    assert.deepEqual(asked, ["issues 200", "index.json 200", "issues 304", "index.json 304"]);
    for (const path of ["/", "/games/0100.json", "/games/01007ef00011e000.json", "/share.json", "/games/../index.js"]) {
        assert.equal((await look(path)).status, 404, path);
    }
    down = true;
    assert.equal((await look("/index.json")).status, 502);
    burst = 0;
    assert.equal((await look("/index.json")).status, 429);
});
