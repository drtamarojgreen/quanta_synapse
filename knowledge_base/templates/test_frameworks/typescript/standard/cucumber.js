// cucumber-js configuration. Step definitions are TypeScript: the test:bdd
// script registers tsx with NODE_OPTIONS="--import tsx" (Node's loader hooks).
// strict (the default) makes undefined and pending steps fail the run.
export default {
  paths: ["features/**/*.feature"],
  import: ["features/support/**/*.ts", "features/step_definitions/**/*.ts"],
  strict: true,
  format: ["progress"],
};
