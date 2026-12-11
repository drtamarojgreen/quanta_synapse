// Example production code. Replace it with your own; keep the tests as a model.

export class DivisionByZero extends Error {
  constructor() {
    super("division by zero");
    this.name = "DivisionByZero";
  }
}

export interface Clock {
  now(): string;
}

export class Calculator {
  private readonly history: number[] = [];

  // The clock is injected so tests can replace it with a test double.
  constructor(private readonly clock?: Clock) {}

  add(a: number, b: number): number {
    return a + b;
  }

  divide(a: number, b: number): number {
    if (b === 0) throw new DivisionByZero();
    return a / b;
  }

  push(value: number): void {
    this.history.push(value);
  }

  total(): number {
    return this.history.reduce((sum, value) => sum + value, 0);
  }

  stampedTotal(): { total: number; at: string } {
    if (!this.clock) throw new Error("no clock configured");
    return { total: this.total(), at: this.clock.now() };
  }
}
