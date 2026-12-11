// Unit tests: one behaviour per test, named after the behaviour.
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

import { Calculator, DivisionByZero, type Clock } from "../../src/calculator";

describe("Calculator", () => {
  let calculator: Calculator;

  beforeEach(() => {
    calculator = new Calculator(); // fresh state for every test
  });

  it("adds two numbers", () => {
    expect(calculator.add(2, 3)).toBe(5);
  });

  it.each([
    [1, 2],
    [-4, 9],
    [0.5, 0.25],
  ])("adds %d and %d commutatively", (a, b) => {
    expect(calculator.add(a, b)).toBe(calculator.add(b, a));
  });

  it("divides two numbers", () => {
    expect(calculator.divide(1, 3)).toBeCloseTo(0.3333, 4);
  });

  it("rejects division by zero", () => {
    expect(() => calculator.divide(1, 0)).toThrow(DivisionByZero);
  });

  it("stamps the total with the injected clock", () => {
    const clock: Clock = { now: vi.fn(() => "2026-01-01T00:00:00Z") };
    const calc = new Calculator(clock);
    calc.push(4);
    expect(calc.stampedTotal()).toEqual({ total: 4, at: "2026-01-01T00:00:00Z" });
    expect(clock.now).toHaveBeenCalledOnce();
  });
});

describe("file isolation", () => {
  let dir: string;
  beforeEach(() => {
    dir = mkdtempSync(join(tmpdir(), "test-"));
  });
  afterEach(() => {
    rmSync(dir, { recursive: true, force: true });
  });

  it("writes files only to the test's own directory", () => {
    writeFileSync(join(dir, "out.txt"), "result");
    expect(readFileSync(join(dir, "out.txt"), "utf8")).toBe("result");
  });
});
