// The World holds the state of one scenario; cucumber-js creates a new one for
// every scenario, so state never leaks between scenarios.
import { setWorldConstructor, World, type IWorldOptions } from "@cucumber/cucumber";

import { Calculator } from "../../src/calculator";

export class CalculatorWorld extends World {
  calculator = new Calculator();
  result: number | undefined;
  error: unknown;

  constructor(options: IWorldOptions) {
    super(options);
  }
}

setWorldConstructor(CalculatorWorld);
